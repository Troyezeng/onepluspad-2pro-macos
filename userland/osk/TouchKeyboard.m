// SPDX-License-Identifier: BSD-2-Clause-Patent
// The on-screen keyboard, one in each login session and one at the login window, started by launchd. It types as a HID keyboard.
// On a desktop it is an input method of the palette kind as well, which works beside the user's own and hears whenever the focus
// enters or leaves a client. erhai-osk decides when to show the keyboard. The desktop checks its own session before accepting pointer input.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <InputMethodKit/InputMethodKit.h>
#import <IOKit/hid/IOHIDKeys.h>
#import <IOKit/hidsystem/IOHIDUserDevice.h>
#import <QuartzCore/QuartzCore.h>
#include <sys/stat.h>
#include <mach/mach_time.h>
#include <notify.h>
#include "OskLayout.h"
#include "OskSession.h"
#import "ScreenshotKeys.h"
#include "PadDevice.h"

// From one field to the next the focus leaves and enters, up to 0.26 s apart on this tablet: the keyboard waits that long to lower.
static const NSTimeInterval kNextField = 0.3;
// The system ignores a caps lock shorter than 75 ms (IOHIDFamily IOHIDKeyboardFilter.mm, kCapsLockDelayMS).
static const NSTimeInterval kCapsLockHold = 0.1;

@interface NSEvent (ErhaiTouchKeyboard)
// Tells when a finger comes down in another process.
+ (id)addBackgroundTouchMonitorWithHandler:(void (^)(void))handler;
@end

// Exported by HIToolbox. TISEnableInputSource asks the user for an input method that is not the system's; option 2 enables it
// directly (macOS 27.3, TSMEnableInputSourceWithOptions).
extern OSStatus TISEnableInputSourceWithOptions(TISInputSourceRef source, uint32_t options);

// SkyLight's.
extern int SLSMainConnectionID(void);
extern uint64_t SLSSpaceCreate(int connection, int one, int zero);
extern CGError SLSSpaceSetAbsoluteLevel(int connection, uint64_t space, int level);
extern CGError SLSShowSpaces(int connection, CFArrayRef spaces);
extern CGError SLSSpaceAddWindowsAndRemoveFromSpaces(int connection, uint64_t space, CFArrayRef windows, int kinds);

// The lock screen is in a space at absolute level 300 (loginwindow, kSLSSpaceAbsoluteLevelScreenLock), before every window of
// the desktop's, whatever that window's own level.
static void putAboveLockScreen(NSArray<NSWindow *> *windows) {
    const int connection = SLSMainConnectionID();
    const uint64_t space = SLSSpaceCreate(connection, 1, 0);
    SLSSpaceSetAbsoluteLevel(connection, space, 400);
    SLSShowSpaces(connection, (__bridge CFArrayRef)@[@(space)]);
    SLSSpaceAddWindowsAndRemoveFromSpaces(connection, space, (__bridge CFArrayRef)[windows valueForKey:@"windowNumber"], 7);
}

static OSStatus selectAsInputMethod(void) {
    CFDictionaryRef ours = (__bridge CFDictionaryRef)@{(__bridge id)kTISPropertyBundleID: @TOUCH_KEYBOARD_ID};
    NSArray *sources = CFBridgingRelease(TISCreateInputSourceList(ours, true));
    if (!sources.count) {
        TISRegisterInputSource((__bridge CFURLRef)[NSURL fileURLWithPath:@TOUCH_KEYBOARD_APP]);
        sources = CFBridgingRelease(TISCreateInputSourceList(ours, true));
    }
    TISInputSourceRef source = (__bridge TISInputSourceRef)sources.firstObject;
    const OSStatus error = source ? TISEnableInputSourceWithOptions(source, 2) : paramErr;
    return error ? error : TISSelectInputSource(source);
}

// What each key says on the current keyboard layout, with these modifiers of HIToolbox down.
static NSArray<NSString *> *legendsWith(UInt32 modifiers) {
    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    CFDataRef layout = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData);
    NSMutableArray *legends = [NSMutableArray new];
    for (unsigned key = 0; key < kTouchKeyCount; ++key) {
        UniChar text[4];
        UniCharCount length = 0;
        UInt32 dead = 0;
        if (layout && kTouchKeys[key].mac != kTouchNoCode)
            UCKeyTranslate((const UCKeyboardLayout *)CFDataGetBytePtr(layout), kTouchKeys[key].mac, kUCKeyActionDown, modifiers >> 8,
                           LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &dead, 4, &length, text);
        [legends addObject:kTouchKeys[key].name ? @(kTouchKeys[key].name) : [NSString stringWithCharacters:text length:length]];
    }
    CFRelease(source);
    return legends;
}

@interface KeyView : NSView
@property TouchPart part;
@property (strong) NSEvent *seen;
- (void)touches:(NSEvent *)event;
- (void)forgetFingers;
- (void)cancelFingers;
@end

@interface KeyTouches : NSGestureRecognizer
@end

@interface Keyboard : NSObject
@property (readonly) uint64_t interaction;
- (BOOL)padActive;
- (BOOL)padEligible;
- (BOOL)inputSuspended;
- (uint8_t)padButtons;
- (void)padFinger:(uint64_t)finger phase:(PadPhase)phase hit:(PadRole)hit point:(NSPoint)p;
- (void)switchPad:(BOOL)active show:(BOOL)show;
- (void)up:(unsigned)key tapped:(BOOL)tapped;
- (void)press:(unsigned)key at:(NSTimeInterval)time;
- (void)lift:(unsigned)key at:(NSTimeInterval)time;
- (void)enter:(id)controller client:(id<IMKTextInput>)client;
- (void)leave:(id)controller;
- (void)iconTouches:(NSEvent *)event;
- (void)discardEvent:(NSEvent *)event;
- (BOOL)isOn:(unsigned)key;
- (NSString *)legend:(unsigned)key;
@end

static Keyboard *keyboard;

static int layoutToken(pid_t owner) {
    NSString *name = [NSString stringWithFormat:@"user.uid.%u.org.erhai.osk.layout.%d", getuid(), owner];
    int token;
    return notify_register_check(name.UTF8String, &token) == NOTIFY_STATUS_OK ? token : NOTIFY_TOKEN_INVALID;
}

// Keep this inode separate from the lifetime O_EXLOCK. The file holds no data.
static int layoutFile(BOOL publisher) {
    NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:@TOUCH_KEYBOARD_ID ".layout"];
    const int flags = publisher ? O_CREAT | O_RDWR : O_RDONLY;
    int fd = open(path.fileSystemRepresentation, flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (fd < 0) return -1;
    struct stat info;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_uid == getuid() && info.st_nlink == 1) return fd;
    close(fd);
    return -1;
}

@interface TouchKeyboardController : IMKInputController
@end

@implementation TouchKeyboardController
- (void)activateServer:(id)sender {
    [keyboard enter:self client:sender];
}

- (void)deactivateServer:(id)sender {
    (void)sender;
    [keyboard leave:self];
}
@end

// AppKit gives a finger to gesture recognizers only, and to a view without one the clicks it makes of it.
@implementation KeyTouches
- (void)dispatchTouches:(NSEvent *)event {
    if (self.state != NSGestureRecognizerStateBegan && self.state != NSGestureRecognizerStateChanged) return;
    const uint64_t began = keyboard.interaction;
    if ([self.view isKindOfClass:KeyView.class]) [(KeyView *)self.view touches:event];
    else [keyboard iconTouches:event];
    if (!erhai_osk_current(began, keyboard.interaction)) [keyboard discardEvent:event];
}

- (void)reset {
    if ([self.view isKindOfClass:KeyView.class]) [(KeyView *)self.view cancelFingers];
    else [keyboard iconTouches:nil];
    [super reset];
}

- (void)touchesBeganWithEvent:(NSEvent *)event {
    [super touchesBeganWithEvent:event];
    if (self.state == NSGestureRecognizerStatePossible) self.state = NSGestureRecognizerStateBegan;
    [self dispatchTouches:event];
}

- (void)touchesMovedWithEvent:(NSEvent *)event {
    [super touchesMovedWithEvent:event];
    [self dispatchTouches:event];
}

- (void)touchesEndedWithEvent:(NSEvent *)event {
    [super touchesEndedWithEvent:event];
    [self dispatchTouches:event];
    if (![event touchesMatchingPhase:NSTouchPhaseTouching inView:self.view].count) self.state = NSGestureRecognizerStateEnded;
}

- (void)touchesCancelledWithEvent:(NSEvent *)event {
    [super touchesCancelledWithEvent:event];
    [self dispatchTouches:event];
    if (![event touchesMatchingPhase:NSTouchPhaseTouching inView:self.view].count)
        self.state = NSGestureRecognizerStateCancelled;
}
@end

@implementation KeyView {
    NSMutableDictionary<id<NSCopying>, NSNumber *> *fingers;  // the key under each
    uint64_t nextFinger;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    fingers = [NSMutableDictionary new];
    self.wantsLayer = YES;
    KeyTouches *touches = [[KeyTouches alloc] initWithTarget:nil action:nil];
    touches.allowedTouchTypes = NSTouchTypeMaskDirect;
    [self addGestureRecognizer:touches];
    self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    return self;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)forgetFingers {
    [fingers removeAllObjects];
}

- (void)cancel:(id<NSCopying>)finger {
    NSNumber *key = fingers[finger];
    [fingers removeObjectForKey:finger];
    if (key && kTouchKeys[key.unsignedIntValue].usage != kTouchHide) [keyboard up:key.unsignedIntValue tapped:NO];
}

// A recognizer reset can end delivery without another event for the remaining fingers.
- (void)cancelFingers {
    if (!fingers.count) return;
    if (keyboard.padActive) {
        [fingers removeAllObjects];
        [keyboard padFinger:0 phase:kPadCancelAll hit:kPadNone point:NSZeroPoint];
    } else {
        for (id finger in fingers.allKeys)
            if (![finger isEqual:@"mouse"]) [self cancel:finger];
    }
}

- (void)lift:(id<NSCopying>)finger at:(NSTimeInterval)time {
    NSNumber *key = fingers[finger];
    if (!key) return;
    [fingers removeObjectForKey:finger];
    [keyboard lift:key.unsignedIntValue at:time];
}

- (void)press:(id<NSCopying>)finger point:(NSPoint)p at:(NSTimeInterval)time {
    const NSSize size = self.bounds.size;
    const unsigned key = touch_hit((float)p.x, (float)p.y, self.part, (float)size.width, (float)size.height);
    if (fingers[finger]) return;
    if (key == kTouchKeyCount) return;
    fingers[finger] = @(key);
    [keyboard press:key at:time];
}

// One event can carry a finger that lifts and one that lands, and then comes twice.
- (void)touches:(NSEvent *)event {
    uintptr_t last = (uintptr_t)(__bridge void *)_seen;
    if (!pad_event(&last, (uintptr_t)(__bridge void *)event)) return;
    _seen = event;
    if (keyboard.inputSuspended) return;
    const uint64_t began = keyboard.interaction;
    if (keyboard.padActive) {
        if (self.part != kTouchWhole) return;
        const NSSize size = self.bounds.size;
        static const NSTouchPhase phases[] = {NSTouchPhaseBegan, NSTouchPhaseMoved, NSTouchPhaseEnded, NSTouchPhaseCancelled};
        // An independent normal end in this batch still owns its action.
        const BOOL others = [event touchesMatchingPhase:NSTouchPhaseTouching | NSTouchPhaseEnded inView:self].count != 0;
        for (unsigned i = 0; i < sizeof(kPadOrder) / sizeof(*kPadOrder); ++i) {
            const PadPhase phase = kPadOrder[i];
            for (NSTouch *t in [event touchesMatchingPhase:phases[phase] inView:self]) {
                const PadPhase step = pad_phase(phase, others);
                if (step == kPadCancelAll) {
                    if (!fingers[t.identity]) continue;
                    [fingers removeAllObjects];
                    return [keyboard padFinger:0 phase:step hit:kPadNone point:NSZeroPoint];
                }
                if (step == kPadBegan && !fingers[t.identity]) fingers[t.identity] = @(++nextFinger);
                const uint64_t finger = fingers[t.identity].unsignedLongLongValue;
                if (!finger) continue;
                if (step == kPadEnded || step == kPadCancelled) [fingers removeObjectForKey:t.identity];
                const NSPoint p = [t locationInView:self];
                [keyboard padFinger:finger phase:step hit:pad_hit(p.x, p.y, size.width, size.height) point:p];
                if (!erhai_osk_current(began, keyboard.interaction)) return;
            }
        }
        return;
    }
    for (NSTouch *t in [event touchesMatchingPhase:NSTouchPhaseCancelled inView:self])
        [self cancel:t.identity];
    for (NSTouch *t in [event touchesMatchingPhase:NSTouchPhaseEnded inView:self]) {
        [self lift:(id<NSCopying>)t.identity at:event.timestamp];
        if (!erhai_osk_current(began, keyboard.interaction)) return;
    }
    for (NSTouch *t in [event touchesMatchingPhase:NSTouchPhaseBegan inView:self])
        [self press:(id<NSCopying>)t.identity point:[t locationInView:self] at:event.timestamp];
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    (void)event;
    return YES;
}

// A pen comes as a mouse, and a mouse may type as well.
- (void)mouseDown:(NSEvent *)event {
    if (keyboard.padActive || keyboard.inputSuspended) return;
    const uint64_t began = keyboard.interaction;
    [self lift:@"mouse" at:event.timestamp];
    if (!erhai_osk_current(began, keyboard.interaction)) return;
    [self press:@"mouse" point:[self convertPoint:event.locationInWindow fromView:nil] at:event.timestamp];
}

- (void)mouseUp:(NSEvent *)event {
    if (keyboard.padActive || keyboard.inputSuspended) return;
    [self lift:@"mouse" at:event.timestamp];
}

- (void)drawRect:(NSRect)dirty {
    const float width = (float)self.bounds.size.width, height = (float)self.bounds.size.height;
    const CGFloat unit = height / kTouchRows;
    [NSColor.unemphasizedSelectedContentBackgroundColor setFill];
    NSRectFill(dirty);
    if (keyboard.padActive) {
        NSArray *labels = @[@"L", @"R", @"keyboard", @"keyboard.chevron.compact.down"];
        for (unsigned i = kPadPrimary; i < kPadCount; ++i) {
            const TouchRect r = pad_rect((PadRole)i, width, height);
            [self drawCap:r unit:unit label:labels[i - kPadPrimary] symbol:i >= kPadReturn
                     small:NO on:(keyboard.padButtons & (1u << (i - kPadPrimary))) != 0];
        }
        return;
    }
    for (unsigned key = 0; key < kTouchKeyCount; ++key) {
        const TouchRect r = touch_rect(key, self.part, width, height);
        if (!r.w) continue;
        NSString *label = kTouchKeys[key].usage == kTouchSpace ? nil : [keyboard legend:key];
        [self drawCap:r unit:unit label:label symbol:touch_is_symbol(key) small:kTouchKeys[key].name != NULL on:[keyboard isOn:key]];
    }
}

- (void)drawCap:(TouchRect)r unit:(CGFloat)unit label:(NSString *)label symbol:(BOOL)symbol small:(BOOL)small on:(BOOL)on {
    const NSRect cap = NSInsetRect(NSMakeRect(r.x, r.y, r.w, r.h), unit * 0.05, unit * 0.05);
    if (![self needsToDrawRect:cap]) return;
    [on ? NSColor.controlAccentColor : NSColor.controlColor setFill];
    [[NSBezierPath bezierPathWithRoundedRect:cap xRadius:unit * 0.12 yRadius:unit * 0.12] fill];
    if (!label) return;

    NSColor *ink = on ? NSColor.alternateSelectedControlTextColor : NSColor.controlTextColor;
    const CGFloat size = unit * (small ? 0.24 : 0.4);
    if (symbol) {
        NSImageSymbolConfiguration *look = [[NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightRegular]
            configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithHierarchicalColor:ink]];
        NSImage *image = [[NSImage imageWithSystemSymbolName:label accessibilityDescription:nil]
            imageWithSymbolConfiguration:look];
        const NSSize extent = image.size;
        [image drawInRect:NSMakeRect(NSMidX(cap) - extent.width / 2, NSMidY(cap) - extent.height / 2, extent.width, extent.height)
                 fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    } else {
        NSDictionary *look = @{NSFontAttributeName: [NSFont systemFontOfSize:size], NSForegroundColorAttributeName: ink};
        const NSSize extent = [label sizeWithAttributes:look];
        [label drawAtPoint:NSMakePoint(NSMidX(cap) - extent.width / 2, NSMidY(cap) - extent.height / 2)
                            withAttributes:look];
    }
}
@end

@implementation Keyboard {
    IMKServer *server;
    IOHIDUserDeviceRef device;
    IOHIDUserDeviceRef pointer;
    TouchPad pad;
    uint64_t applied;
    unsigned blocked, pendingSessionChanges;
    BOOL observing;
    id fingers, mice;  // the monitors of presses in other applications
    int modeToken, seenToken;
    int layout, layoutFD;
    uint64_t generation, slides;
    BOOL arranging;
    TouchState state;
    NSTimeInterval since[kTouchKeyCount];
    BOOL capsLock;
    NSArray<NSString *> *legends;

    NSStatusItem *item;
    NSEvent *iconEvent;
    id iconFinger;
    NSTimeInterval iconDown;
    uint64_t pressed;
    bool armed;
    BOOL allowed, tracking, wasShown, wasPad;
    // The whole keyboard or its left half, and the right half.
    NSArray<NSPanel *> *panels;
    NSArray<KeyView *> *views;
    BOOL split;  // wanted; in portrait it is whole all the same
    BOOL shown, atTop;

    ErhaiOskRise rise;
    __weak id focus;  // the controller of the client that has it
    NSRect caret;     // where, empty when the client does not tell
    ErhaiOskFocus query;
    unsigned looks, obsoleteLooks;  // Only probes from the current interaction can account for a mouse event.
}

@synthesize interaction;

- (instancetype)init {
    self = [super init];
    const BOOL desktop = getuid() != 0;  // launchd runs the login window's as root
    if (desktop) {
        server = [[IMKServer alloc] initWithName:@TOUCH_KEYBOARD_ID "_Connection" bundleIdentifier:@TOUCH_KEYBOARD_ID];
        const OSStatus error = selectAsInputMethod();
        if (error) {
            // Without a device erhai-osk takes the system's keyboard, and launchd tries again.
            NSLog(@"not an input method: %d", (int)error);
            exit(1);
        }
    }
    [self publish];
    layout = layoutToken(getpid());
    layoutFD = layoutFile(YES);
    panels = @[[self newPanel], [self newPanel]];
    views = @[panels[0].contentView.subviews[0], panels[1].contentView.subviews[0]];
    putAboveLockScreen(panels);
    split = [NSUserDefaults.standardUserDefaults boolForKey:@"split"];

    if (desktop) {
        NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"];
        item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        item.button.image = [NSImage imageWithSystemSymbolName:@"keyboard" accessibilityDescription:name];
        item.button.toolTip = name;
        item.button.target = self;
        item.button.action = @selector(toggle);
        KeyTouches *icon = [[KeyTouches alloc] initWithTarget:nil action:nil];
        icon.allowedTouchTypes = NSTouchTypeMaskDirect;
        [item.button addGestureRecognizer:icon];
    }

    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(screenChanged)
                                               name:NSApplicationDidChangeScreenParametersNotification object:nil];
    NSNotificationCenter *workspace = NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSString *name in @[NSWorkspaceWillSleepNotification, NSWorkspaceDidWakeNotification,
                             NSWorkspaceSessionDidResignActiveNotification, NSWorkspaceSessionDidBecomeActiveNotification])
        [workspace addObserver:self selector:@selector(sessionChanged:) name:name object:nil];
    NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
    if (desktop && workspace && center) {
        for (NSString *name in @[@"com.apple.screenIsLocked", @"com.apple.screenIsUnlocked"])
            [center addObserver:self selector:@selector(sessionChanged:) name:name object:nil
             suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
        observing = YES;
    }
    [workspace addObserver:self selector:@selector(tellSeen) name:NSWorkspaceScreensDidWakeNotification object:nil];
    // AppKit holds these back from an application that is not active, and this one never is.
    [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(relabel)
                                                          name:(__bridge NSString *)kTISNotifySelectedKeyboardInputSourceChanged object:nil
                                            suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    [self relabel];
    fingers = [NSEvent addBackgroundTouchMonitorWithHandler:^{ [self touchedElsewhere]; }];
    // A pen comes as a mouse. A press while the focus is being looked at is what an application makes of the finger.
    mice = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown handler:^(NSEvent *event) {
        if (self.padActive) return;
        if (event.subtype == NSEventSubtypeTabletPoint) [self touchedElsewhere];
        else if (self->looks == self->obsoleteLooks) erhai_osk_pressed(&self->rise, true);
    }];
    if (desktop) watchScreenshotKeys(^{ [self takeScreenshot]; });
    if (notify_register_check([NSString stringWithFormat:@ERHAI_OSK_SEEN_FORMAT, getuid()].UTF8String, &seenToken))
        seenToken = NOTIFY_TOKEN_INVALID;
    const char *mode = [NSString stringWithFormat:@ERHAI_OSK_MODE_FORMAT, getuid()].UTF8String;
    if (notify_register_dispatch(mode, &modeToken, dispatch_get_main_queue(), ^(int token) {
        (void)token;
        [self readMode];
    }) != NOTIFY_STATUS_OK) {
        modeToken = NOTIFY_TOKEN_INVALID;
        observing = NO;
    }
    [self readMode];
    return self;
}


- (NSPanel *)newPanel {
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSZeroRect styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                  backing:NSBackingStoreBuffered defer:NO];
    panel.level = kCGAssistiveTechHighWindowLevel;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                               NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    panel.hidesOnDeactivate = NO;
    panel.canBecomeVisibleWithoutLogin = YES;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.contentView.wantsLayer = YES;
    [panel.contentView addSubview:[[KeyView alloc] initWithFrame:panel.contentView.bounds]];
    return panel;
}

- (void)sessionChanged:(NSNotification *)note {
    // Preserve the order across queues and close the input gate before handing a notice to the main queue.
    @synchronized (self) {
        if (!NSThread.isMainThread || pendingSessionChanges) {
            ++pendingSessionChanges;
            dispatch_async(dispatch_get_main_queue(), ^{
                [self applySession:note];
                @synchronized (self) {
                    --self->pendingSessionChanges;
                }
            });
            return;
        }
    }
    [self applySession:note];
}

- (void)applySession:(NSNotification *)note {
    NSString *name = note.name;
    const BOOL stop = [name isEqual:NSWorkspaceWillSleepNotification] ||
                      [name isEqual:NSWorkspaceSessionDidResignActiveNotification] || [name isEqual:@"com.apple.screenIsLocked"];
    unsigned reason = ERHAI_OSK_LOCKED;
    if ([name isEqual:NSWorkspaceWillSleepNotification] || [name isEqual:NSWorkspaceDidWakeNotification]) reason = ERHAI_OSK_ASLEEP;
    if ([name isEqual:NSWorkspaceSessionDidResignActiveNotification] || [name isEqual:NSWorkspaceSessionDidBecomeActiveNotification])
        reason = ERHAI_OSK_INACTIVE;
    if (erhai_osk_session(&blocked, reason, stop, self.padActive)) rise.up = false;
    if (stop) [self resetInput];
}

- (BOOL)padEligible {
    @synchronized (self) {
        if (pendingSessionChanges) return NO;
    }
    uint64_t requested;
    if (!observing || !applied || notify_get_state(modeToken, &requested) || requested != applied) return NO;
    NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return erhai_osk_session_allowed((__bridge CFDictionaryRef)session, (__bridge CFNumberRef)@(getuid()), blocked != 0, rise.mode);
}

- (BOOL)padActive { return pointer != NULL; }
- (BOOL)inputSuspended { return !shown || arranging; }
- (uint8_t)padButtons { return pad.buttons; }

static bool sendPad(void *context, PadReport report) {
    PadOutput *out = context;
    if ((report.buttons || report.x || report.y) && !keyboard.padEligible) {
        out->revoked = true;
        return false;
    }
    IOReturn error = IOHIDUserDeviceHandleReportWithTimeStamp(out->device, mach_absolute_time(),
                                                              (const uint8_t *)&report, sizeof(report));
    if (error) {
        const BOOL releasing = (out->before & ~report.buttons) != 0;
        NSLog(@"pointer %s: %#x", releasing ? "release unconfirmed" : "input failed", (unsigned)error);
    }
    return error == kIOReturnSuccess;
}

- (void)padFinger:(uint64_t)finger phase:(PadPhase)phase hit:(PadRole)hit point:(NSPoint)p {
    if (!pointer) return;
    if (!self.padEligible) return [self switchPad:NO show:NO];
    PadOutput out = {pointer, pad.buttons, false};
    PadRole action = pad_touch(&pad, finger, phase, hit, p.x, p.y, sendPad, &out);
    if (action != kPadNone) {
        const BOOL show = !out.revoked && self.padEligible && pad_show(action, rise.up);
        return [self switchPad:NO show:show];
    }
    if (out.before != pad.buttons) views[0].needsDisplay = YES;
}

static NSScreen *internalScreen(void) {
    for (NSScreen *s in NSScreen.screens)
        if (CGDisplayIsBuiltin([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue])) return s;
    return nil;
}

- (void)switchPad:(BOOL)active show:(BOOL)show {
    if (!active) {
        rise.up = show;
        return [self resetInput];
    }
    NSScreen *screen = internalScreen();
    if (pointer || !screen || !self.padEligible) return;
    const uint64_t began = interaction;
    NSDictionary *properties = @{@kIOHIDReportDescriptorKey: [NSData dataWithBytes:kPadDescriptor length:sizeof(kPadDescriptor)],
                                 @kIOHIDProductKey: @ERHAI_OSK_PAD_PRODUCT(TOUCH_KEYBOARD_PRODUCT),
                                 @kIOHIDSerialNumberKey: @(getuid()).stringValue};
    IOHIDUserDeviceRef next = IOHIDUserDeviceCreateWithProperties(NULL, (__bridge CFDictionaryRef)properties, 0);
    if (!next) return NSLog(@"the system refused the HID pointer");
    IOHIDUserDeviceSetDispatchQueue(next, dispatch_queue_create(TOUCH_KEYBOARD_ID, DISPATCH_QUEUE_SERIAL));
    // The queue can still be draining when the user opens a new pointer.
    IOHIDUserDeviceSetCancelHandler(next, ^{ CFRelease(next); });
    IOHIDUserDeviceActivate(next);
    if (!self.padEligible || !erhai_osk_current(began, interaction)) return IOHIDUserDeviceCancel(next);
    const PadReport neutral = {0};
    IOReturn error = IOHIDUserDeviceHandleReportWithTimeStamp(next, mach_absolute_time(), (const uint8_t *)&neutral, sizeof(neutral));
    if (error) NSLog(@"pointer initial report failed: %#x", (unsigned)error);
    if (error || !self.padEligible || !erhai_osk_current(began, interaction) || ![self beginLayout:YES])
        return IOHIDUserDeviceCancel(next);
    [self letGo];
    pointer = next;
    [self arrange:screen after:0];
}

#pragma mark Keys

- (void)publish {
    NSDictionary *properties = @{
        @kIOHIDReportDescriptorKey: [NSData dataWithBytes:kTouchDescriptor length:sizeof(kTouchDescriptor)],
        @kIOHIDProductKey: @TOUCH_KEYBOARD_PRODUCT,
        // Every login session has a keyboard, and all of them see each other's.
        @kIOHIDSerialNumberKey: @(getuid()).stringValue,
        @kIOHIDBuiltInKey: @YES,
        // IOHIDEventDriver::parseKeyboardElement takes the Globe key only from a keyboard with this property.
        @"AppleVendorSupported": @YES,
    };
    device = IOHIDUserDeviceCreateWithProperties(NULL, (__bridge CFDictionaryRef)properties, IOHIDUserDeviceOptionsCreateOnActivate);
    if (!device) {
        NSLog(@"the system refused the HID keyboard");
        exit(1);
    }
    IOHIDUserDeviceRegisterSetReportBlock(device, ^(IOHIDReportType type, uint32_t identifier, const uint8_t *report, CFIndex length) {
        (void)type, (void)identifier;
        const BOOL lit = length > 0 && report[0] & 1;
        dispatch_async(dispatch_get_main_queue(), ^{
            self->capsLock = lit;
            [self relabel];
        });
        return kIOReturnSuccess;
    });
    // Not the main queue: the system waits for the answer to a report, and the main thread may be waiting for an application.
    IOHIDUserDeviceSetDispatchQueue(device, dispatch_queue_create(TOUCH_KEYBOARD_ID, DISPATCH_QUEUE_SERIAL));
    IOHIDUserDeviceActivate(device);
}

- (void)send:(TouchReports)out {
    for (unsigned i = 0; i < out.count; ++i)
        IOHIDUserDeviceHandleReportWithTimeStamp(device, mach_absolute_time(), (const uint8_t *)&out.report[i], sizeof(TouchReport));
}

- (void)press:(unsigned)key at:(NSTimeInterval)time {
    since[key] = time;
    if (kTouchKeys[key].usage == kTouchHide) return;
    const uint8_t before = state.now.modifiers;
    [self send:touch_down(&state, key)];
    [self redraw:key from:before];
}

- (void)lift:(unsigned)key at:(NSTimeInterval)time {
    const NSTimeInterval held = time - since[key];
    // The time after which AppKit's press gesture takes a press for more than a click.
    const BOOL tapped = held < NSEvent.doubleClickInterval;
    if (kTouchKeys[key].usage == kTouchHide) {
        if (tapped) {
            rise.up = false;
        } else {
            split = !split;
            [NSUserDefaults.standardUserDefaults setBool:split forKey:@"split"];
        }
        return [self resetInput];
    }
    const uint64_t began = interaction;
    if (kTouchKeys[key].usage == kTouchCapsLock && held < kCapsLockHold)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((kCapsLockHold - held) * NSEC_PER_SEC)), dispatch_get_main_queue(),
                       ^{ if (erhai_osk_current(began, self->interaction)) [self up:key tapped:tapped]; });
    else
        [self up:key tapped:tapped];
}

- (void)up:(unsigned)key tapped:(BOOL)tapped {
    const uint8_t before = state.now.modifiers;
    [self send:touch_up(&state, key, tapped)];
    [self redraw:key from:before];
}

// As a real keyboard would: what the shortcut does stays the user's to set.
- (void)takeScreenshot {
    if (pointer) {
        const BOOL eligible = self.padEligible;
        [self switchPad:NO show:eligible && rise.up];
        if (!eligible || !self.padEligible) return;
    } else {
        NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
        if (!session || [session[@"CGSSessionScreenIsLocked"] boolValue]) return;  // there they are erhai-osk's
        [self letGo];
    }
    TouchReport reports[4];
    touch_shortcut(0x0a, 0x20, reports);  // left Shift and Command, and 3
    for (unsigned i = 0; i < 4; ++i)
        IOHIDUserDeviceHandleReportWithTimeStamp(device, mach_absolute_time(), (const uint8_t *)&reports[i], sizeof(TouchReport));
}

static void clearKeys(void *context) {
    Keyboard *owner = (__bridge Keyboard *)context;
    for (KeyView *view in owner->views) [view forgetFingers];
    [owner send:touch_release(&owner->state)];
}

- (void)letGo {
    ++interaction;
    obsoleteLooks = looks;
    armed = false;
    iconFinger = nil;
    pad_disconnect(&pointer, &pad, clearKeys, (__bridge void *)self);
    [self relabel];
}

- (void)redraw:(unsigned)key from:(uint8_t)modifiers {
    if (modifiers != state.now.modifiers) {
        [self relabel];
        return;
    }
    for (KeyView *view in views) {
        const TouchRect r = touch_rect(key, view.part, (float)view.bounds.size.width, (float)view.bounds.size.height);
        [view setNeedsDisplayInRect:NSMakeRect(r.x, r.y, r.w, r.h)];
    }
}

- (void)relabel {
    const uint8_t down = state.now.modifiers;
    // Bits 1 and 5, 2 and 6: the left and right shift and option.
    legends = legendsWith((down & 0x22 ? shiftKey : 0) | (down & 0x44 ? optionKey : 0) | (capsLock ? alphaLock : 0));
    for (KeyView *view in views) view.needsDisplay = YES;
}

- (BOOL)isOn:(unsigned)key {
    return state.fingers[key] || state.now.modifiers & touch_modifier(key) || (capsLock && kTouchKeys[key].usage == kTouchCapsLock);
}

- (NSString *)legend:(unsigned)key {
    return legends[key];
}

#pragma mark Coming and going

// AppKit looks for a new text field after an event of the application's queue, and what a finger does never passes through that:
// a web page, one view with many fields, would keep the focus change to itself until the next key. An event without a meaning, the
// one a script launches a running application with, makes AppKit look. A tap ends before the press gesture takes it for more than
// a click, most of them long before that.
- (void)touchedElsewhere {
    if (self.padActive) return;
    const uint64_t began = interaction;
    erhai_osk_pressed(&rise, false);
    if (rise.up != shown) [self settleAfter:0];
    if (rise.mode != ERHAI_OSK_AUTO) return;
    IMKInputController *controller = focus;
    const uint64_t serial = query.serial;
    const BOOL asks = controller && erhai_osk_ask_selection(rise, query);
    const NSRange before = asks ? controller.client.selectedRange : NSMakeRange(NSNotFound, 0);
    if (!erhai_osk_current(began, interaction)) return;
    for (NSNumber *after in @[@0.25, @(NSEvent.doubleClickInterval + 0.1)]) {
        ++looks;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(after.doubleValue * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            --self->looks;
            if (!erhai_osk_current(began, self->interaction)) {
                --self->obsoleteLooks;
                return;
            }
            const pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
            NSAppleEventDescriptor *nothing = [NSAppleEventDescriptor
                appleEventWithEventClass:kASAppleScriptSuite eventID:kASLaunchEvent
                        targetDescriptor:[NSAppleEventDescriptor descriptorWithProcessIdentifier:front]
                                returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
            [nothing sendEventWithOptions:NSAppleEventSendNoReply | NSAppleEventSendNeverInteract timeout:0 error:nil];
            if (!asks || self->rise.up || self->focus != controller || serial != self->query.serial) return;
            const NSRange now = controller.client.selectedRange;
            const BOOL blank = !controller.client.length;
            if (!erhai_osk_current(began, self->interaction) || self->focus != controller || serial != self->query.serial) return;
            erhai_osk_looked(&self->rise, now.length, !NSEqualRanges(now, before), blank);
            if (self->rise.up) [self settleAfter:0];
        });
    }
}

- (void)enter:(id)controller client:(id<IMKTextInput>)client {
    focus = controller;
    query.pending = true;
    const uint64_t serial = ++query.serial, began = interaction;
    // The client is still busy with the focus change it reports.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->focus != controller || serial != self->query.serial) return;
        NSRect latest = NSZeroRect;
        [client attributesForCharacterIndex:0 lineHeightRectangle:&latest];
        // Without a field in the focus the length is INT_MAX. The Finder's icons take text too, to select a file by its name.
        const BOOL text = client.length != INT_MAX && ![client.validAttributesForMarkedText containsObject:@"__NSUsesFloatingInputWindow"];
        if (self->focus != controller ||
            !erhai_osk_update_focus(&self->query, serial, &self->rise, text, began, self->interaction)) return;
        self->caret = latest;
        // A late caret can reposition the keyboard we returned to, but cannot reopen a hidden one.
        if (erhai_osk_current(began, self->interaction) || (self->shown && self->rise.up && !self->pointer))
            [self settleAfter:self->rise.up ? 0 : kNextField];
    });
}

- (void)leave:(id)controller {
    // The next client may enter before this one leaves.
    if (focus != controller) return;
    focus = nil;
    ++query.serial;
    query.pending = false;
    caret = NSZeroRect;
    erhai_osk_focused(&rise, false);
    [self settleAfter:rise.up ? 0 : kNextField];
}

// The same event can reach both halves or a newly displayed view.
- (void)discardEvent:(NSEvent *)event {
    for (KeyView *view in views) view.seen = event;
}

- (void)iconTouches:(NSEvent *)event {
    if (event && iconEvent == event) return;
    if (event) iconEvent = event;
    NSSet<NSTouch *> *touches = [event touchesMatchingPhase:NSTouchPhaseAny inView:item.button];
    NSTouch *t = touches.count == 1 ? touches.anyObject : nil;
    const BOOL eligible = event && self.padEligible;
    const BOOL alreadyTracking = tracking;
    tracking = [event touchesMatchingPhase:NSTouchPhaseTouching inView:item.button].count != 0;
    if (pointer && event && !eligible) return [self switchPad:NO show:NO];
    if (!alreadyTracking && t.phase == NSTouchPhaseBegan) {
        iconFinger = t.identity;
        iconDown = event.timestamp;
        pressed = interaction;
        wasShown = shown;
        wasPad = self.padActive;
        allowed = eligible;
        armed = true;
    }
    if (![iconFinger isEqual:t.identity] || t.phase == NSTouchPhaseCancelled || (allowed && !eligible) ||
        !NSPointInRect([t locationInView:item.button], item.button.bounds)) {
        iconFinger = nil;
        armed = false;
        return;
    }
    if (t.phase != NSTouchPhaseEnded) return;
    iconFinger = nil;
    enum ErhaiOskAction action = erhai_osk_icon(&armed, erhai_osk_current(pressed, interaction), event.timestamp - iconDown,
                                               NSEvent.doubleClickInterval, allowed, eligible, wasPad, wasShown);
    if (action != ERHAI_OSK_IGNORE) [self switchPad:action == ERHAI_OSK_PAD show:action != ERHAI_OSK_HIDE];
}

- (void)toggle {
    NSEvent *event = NSApp.currentEvent;
    if (tracking || (event.type != NSEventTypeLeftMouseDown && event.type != NSEventTypeLeftMouseUp) ||
        event.subtype == NSEventSubtypeTouch) return;
    [self switchPad:NO show:!shown];
}

- (void)readMode {
    uint64_t asked = 0;
    [self letGo];
    [self beginLayout:NO];
    applied = modeToken != NOTIFY_TOKEN_INVALID && !notify_get_state(modeToken, &asked) ? asked : 0;
    if ((applied & ERHAI_OSK_MODE_BITS) > ERHAI_OSK_ALWAYS) applied = 0;
    if (applied) erhai_osk_set_mode(&rise, (enum ErhaiOskMode)(asked & ERHAI_OSK_MODE_BITS));
    [self arrange:internalScreen() after:0];
    // The slide up, and the lock screen's own coming.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [self tellSeen]; });
}

// To erhai-osk, which takes the system's keyboard for one that does not show: the window list is in order from the front.
- (void)tellSeen {
    uint64_t asked = 0;
    if (!applied || notify_get_state(modeToken, &asked) ||
        !erhai_osk_seen(asked, applied, shown, !pointer && !arranging)) return;
    for (NSDictionary *window in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
        if ([window[(__bridge id)kCGWindowOwnerName] isEqual:@"loginwindow"]) return;
        if ([window[(__bridge id)kCGWindowNumber] integerValue] != panels[0].windowNumber) continue;
        if (seenToken == NOTIFY_TOKEN_INVALID || notify_set_state(seenToken, asked)) return;
        notify_post([NSString stringWithFormat:@ERHAI_OSK_SEEN_FORMAT, getuid()].UTF8String);
        return;
    }
}

- (void)screenChanged {
    if (pointer && !self.padEligible) rise.up = false;
    [self resetInput];
}

- (void)resetInput {
    [self letGo];
    [self beginLayout:NO];
    [self arrange:internalScreen() after:0];
}

// Only entry can be refused. A diagnostic failure must never keep a button down.
- (BOOL)beginLayout:(BOOL)entering {
    const uint64_t next = generation + kLayoutCount;
    if (!erhai_layout_write(layout, &layoutFD, next)) {
        NSLog(@"cannot mark keyboard layout change");
        if (entering) return NO;
    }
    generation = next;
    arranging = YES;
    return YES;
}

- (void)publishLayout:(uint64_t)batch {
    if (slides || batch != generation) return;
    for (NSPanel *panel in panels) [panel displayIfNeeded];
    if (batch != generation) return;
    arranging = NO;
    if (layout == NOTIFY_TOKEN_INVALID || layoutFD < 0) return;
    unsigned kind = !shown ? kLayoutHidden : pointer ? kLayoutPad :
                    views[0].part == kTouchWhole ? kLayoutWhole : kLayoutSplit;
    if (panels[0].visible != shown || panels[1].visible != (kind == kLayoutSplit) ||
        !erhai_layout_write(layout, &layoutFD, generation + kind)) NSLog(@"cannot publish keyboard layout");
}

- (void)settleAfter:(NSTimeInterval)delay {
    // Focus still updates rise and the caret, but only a new entry positions the trackpad.
    if (pointer) {
        if (!self.padEligible) [self switchPad:NO show:NO];
        return;
    }
    NSScreen *screen = internalScreen();
    if (shown && (!screen || !rise.up)) [self letGo];
    [self beginLayout:NO];
    [self arrange:screen after:delay];
}

- (void)arrange:(NSScreen *)screen after:(NSTimeInterval)delay {
    const BOOL raise = screen && (pointer || rise.up);
    if (raise) {
        NSRect place = screen.frame;
        const CGFloat across = place.size.width, tall = place.size.height;
        const enum ErhaiRightPanel right = erhai_osk_right_panel(self.padActive, split, across > tall, shown);
        const BOOL halves = right != ERHAI_RIGHT_OUT;
        if (!halves) {
            [panels[1] orderOut:nil];
            [views[1].layer removeAnimationForKey:@"slide"];
        }
        place.size.height = touch_height((float)(halves ? tall : across), (float)tall);
        // Not over the password, which is in the lower half. A caret may have no width, and then intersects nothing.
        atTop = rise.mode == ERHAI_OSK_ALWAYS ||
                (!NSEqualRects(caret, NSZeroRect) && NSIntersectsRect(NSInsetRect(caret, -1, -1), place));
        if (atTop) place.origin.y = NSMaxY(screen.visibleFrame) - place.size.height;
        views[0].part = halves ? kTouchLeftHalf : kTouchWhole;
        views[1].part = kTouchRightHalf;
        if (halves) place.size.width = tall * kTouchPartQuarters[kTouchLeftHalf] / kTouchRowQuarters;
        [panels[0] setFrame:place display:YES];
        if (halves) {
            place.size.width = tall * kTouchPartQuarters[kTouchRightHalf] / kTouchRowQuarters;
            place.origin.x = NSMaxX(screen.frame) - place.size.width;
            [panels[1] setFrame:place display:YES];
            if (right == ERHAI_RIGHT_FRONT) [panels[1] orderFrontRegardless];
        }
    }
    if (raise == shown && !slides) return [self publishLayout:generation];
    shown = raise;
    // The transaction waits for both layers, including animations removed before they finish.
    const uint64_t batch = generation;
    slides = batch;
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{ [self didSlide:batch]; }];

    for (KeyView *view in views) {
        if (view == views[1] && views[0].part != kTouchLeftHalf) continue;
        CALayer *layer = view.layer;
        const CGFloat height = view.frame.size.height, below = layer.superlayer.contentsAreFlipped ? height : -height;
        const CGFloat away = atTop ? -below : below;
        CABasicAnimation *slide = [CABasicAnimation animationWithKeyPath:@"transform.translation.y"];
        slide.fromValue = [layer animationForKey:@"slide"] ? [layer.presentationLayer valueForKeyPath:slide.keyPath] : @(shown ? away : 0);
        slide.toValue = @(shown ? 0 : away);
        slide.duration = NSAnimationContext.currentContext.duration;
        slide.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        slide.beginTime = [layer convertTime:CACurrentMediaTime() fromLayer:nil] + delay;
        slide.fillMode = kCAFillModeBoth;
        slide.removedOnCompletion = shown;
        [layer addAnimation:slide forKey:@"slide"];
        // Before the slide is there, the window would show the keyboard already up.
        if (shown && (view == views[0] || views[0].part == kTouchLeftHalf)) [view.window orderFrontRegardless];
    }
    [CATransaction commit];
}

- (void)didSlide:(uint64_t)batch {
    if (slides != batch || batch != generation) return;
    slides = 0;
    // Only the slide down stays when it is over.
    if (shown) return [self publishLayout:batch];
    for (KeyView *view in views) {
        [view.window orderOut:nil];
        [view.layer removeAnimationForKey:@"slide"];
    }
    [self publishLayout:batch];
}
@end

static NSArray *keyboardWindows(void) {
    NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    if (!list) return nil;
    NSMutableArray *result = [NSMutableArray array];
    for (NSDictionary *window in list) {
        if ([window[(__bridge id)kCGWindowLayer] intValue] != kCGAssistiveTechHighWindowLevel) continue;
        NSNumber *pid = window[(__bridge id)kCGWindowOwnerPID];
        if (!pid) return nil;
        NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid.intValue];
        if (!app.bundleIdentifier) return nil;
        if (![app.bundleIdentifier isEqual:@TOUCH_KEYBOARD_ID]) continue;
        NSNumber *number = window[(__bridge id)kCGWindowNumber];
        NSDictionary *bounds = window[(__bridge id)kCGWindowBounds];
        if (number.unsignedIntValue == kCGNullWindowID || !bounds) return nil;
        [result addObject:@[pid, number, bounds]];
    }
    return result;
}

// Where the running keyboard has its keys, in points from the top left corner of the main display, for a test to touch them. The
// halves are two windows.
static void printDisplays(void) {
    CGDirectDisplayID displays[8];
    uint32_t count = 0;
    CGGetActiveDisplayList(8, displays, &count);
    for (uint32_t i = 0; i < count; ++i) {
        const CGRect r = CGDisplayBounds(displays[i]);
        if (!CGDisplayIsBuiltin(displays[i])) continue;
        printf("display %g %g %g %g rotation %g\n", r.origin.x, r.origin.y, r.size.width, r.size.height,
               CGDisplayRotation(displays[i]));
    }
}

static int printLayout(void) {
    NSArray *plain = legendsWith(0), *shifted = legendsWith(shiftKey);
    NSArray *windows = keyboardWindows();
    if (windows && !windows.count) {
        printDisplays();
        puts("keyboard hidden");
        return 1;
    }
    const unsigned found = (unsigned)windows.count;
    CGRect at[2] = {CGRectZero, CGRectZero};
    if (!found || found > 2) goto uncertain;
    const pid_t owner = [windows[0][0] intValue];
    const int token = layoutToken(owner), fd = layoutFile(NO);
    uint64_t before, after;
    const BOOL valid = erhai_layout_read(token, fd, owner, &before) && [windows isEqual:keyboardWindows()] &&
                       erhai_layout_read(token, fd, owner, &after);
    if (fd >= 0) close(fd);
    if (token != NOTIFY_TOKEN_INVALID) notify_cancel(token);
    if (!valid) goto uncertain;
    for (unsigned i = 0; i < found; ++i) {
        if (![windows[i][0] isEqual:windows[0][0]] ||
            !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)windows[i][2], &at[i]) ||
            CGRectIsEmpty(at[i]) || !isfinite(CGRectGetMaxX(at[i])) || !isfinite(CGRectGetMaxY(at[i]))) goto uncertain;
    }
    if (found == 2 && ([windows[0][1] isEqual:windows[1][1]] || CGRectIntersectsRect(at[0], at[1]) ||
                       at[0].origin.y != at[1].origin.y || at[0].size.height != at[1].size.height)) goto uncertain;
    if (found == 1 && before == after && before % kLayoutCount == kLayoutPad) {
        printDisplays();
        puts("trackpad");
        return 1;
    }
    if (!erhai_osk_keys_visible(before, after, found)) goto uncertain;
    printDisplays();
    for (unsigned i = 0; i < found; ++i) {
        const TouchPart part = found == 1 ? kTouchWhole : at[i].origin.x < at[1 - i].origin.x ? kTouchLeftHalf : kTouchRightHalf;
        printf("keyboard %g %g %g %g\n", at[i].origin.x, at[i].origin.y, at[i].size.width, at[i].size.height);
        for (unsigned key = 0; key < kTouchKeyCount; ++key) {
            const TouchRect r = touch_rect(key, part, (float)at[i].size.width, (float)at[i].size.height);
            if (!r.w) continue;
            printf("key %#x %.1f %.1f %s %s\n", kTouchKeys[key].usage, at[i].origin.x + r.x + r.w / 2, at[i].origin.y + r.y + r.h / 2,
                   [plain[key] UTF8String], [shifted[key] UTF8String]);
        }
    }
    return 0;
uncertain:
    puts("keyboard layout uncertain");
    return 1;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--layout")) return printLayout();
        // launchd starts it, and the text input system may have before: the second waits here, to take over when the first ends.
        NSString *lock = [NSTemporaryDirectory() stringByAppendingPathComponent:@TOUCH_KEYBOARD_ID];
        open(lock.fileSystemRepresentation, O_CREAT | O_EXLOCK | O_CLOEXEC, 0600);
        [NSApplication sharedApplication];
        keyboard = [Keyboard new];
        [NSApp run];
    }
}
