#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include "ucad.h"
#include "native.h"

#include <mach/mach_time.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { UCAD_EVENT_CAP = 1024 };

struct UcadPlatform {
    UcadNative native;
    UcadEvent events[UCAD_EVENT_CAP];
    int head;
    int tail;
    int running;
    NSWindow *window;
    NSView *view;
    id delegate;
    int cursor;
};

static void push_event(UcadPlatform *platform, UcadEvent event)
{
    if (!platform) {
        return;
    }
    int next = (platform->tail + 1) % UCAD_EVENT_CAP;
    if (next == platform->head) {
        return;
    }
    platform->events[platform->tail] = event;
    platform->tail = next;
}

static int mods_of(NSEventModifierFlags flags)
{
    int mods = 0;
    if (flags & NSEventModifierFlagShift) {
        mods |= UCAD_MOD_SHIFT;
    }
    if (flags & NSEventModifierFlagControl) {
        mods |= UCAD_MOD_CTRL;
    }
    if (flags & NSEventModifierFlagOption) {
        mods |= UCAD_MOD_ALT;
    }
    if (flags & NSEventModifierFlagCommand) {
        mods |= UCAD_MOD_SUPER;
    }
    return mods;
}

static int key_of(unsigned short code)
{
    switch (code) {
    case 53:
        return UCAD_KEY_ESCAPE;
    case 36:
    case 76:
        return UCAD_KEY_RETURN;
    case 51:
        return UCAD_KEY_BACKSPACE;
    case 123:
        return UCAD_KEY_LEFT;
    case 124:
        return UCAD_KEY_RIGHT;
    case 49:
        return UCAD_KEY_SPACE;
    case 48:
        return UCAD_KEY_TAB;
    case 117:
        return UCAD_KEY_DELETE;
    case 126:
        return UCAD_KEY_UP;
    case 125:
        return UCAD_KEY_DOWN;
    default:
        return UCAD_KEY_NONE;
    }
}

@interface UcadContentView : NSView
@property (assign) UcadPlatform *platform;
- (void)publishSize;
@end

@interface UcadDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (assign) UcadPlatform *platform;
- (void)menuAction:(id)sender;
@end

@implementation UcadContentView

- (BOOL)isFlipped
{
    return YES;
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (BOOL)isOpaque
{
    return YES;
}

- (CALayer *)makeBackingLayer
{
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB;
    layer.opaque = YES;
    layer.framebufferOnly = YES;
    layer.displaySyncEnabled = YES;
    return layer;
}

- (void)publishSize
{
    UcadPlatform *platform = self.platform;
    if (!platform) {
        return;
    }
    float scale = self.window ? (float)self.window.backingScaleFactor : 1.0f;
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    uint32_t width = (uint32_t)llround(self.bounds.size.width * (double)scale);
    uint32_t height = (uint32_t)llround(self.bounds.size.height * (double)scale);
    platform->native.width_px = width;
    platform->native.height_px = height;
    platform->native.scale = scale;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = UCAD_EVENT_RESIZE;
    event.width_px = width;
    event.height_px = height;
    event.scale = scale;
    push_event(platform, event);
}

- (void)setFrameSize:(NSSize)size
{
    [super setFrameSize:size];
    [self publishSize];
}

- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    [self publishSize];
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    NSArray<NSTrackingArea *> *areas = [self.trackingAreas copy];
    for (NSTrackingArea *area in areas) {
        [self removeTrackingArea:area];
    }
    [areas release];
    NSTrackingArea *area = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:area];
    [area release];
}

- (void)applyCursor
{
    if (!self.platform) {
        return;
    }
    NSCursor *chosen = self.platform->cursor == UCAD_CURSOR_RESIZE_X ? [NSCursor resizeLeftRightCursor]
                                                                      : [NSCursor arrowCursor];
    [chosen set];
}

- (void)resetCursorRects
{
    [super resetCursorRects];
    NSCursor *chosen = (self.platform && self.platform->cursor == UCAD_CURSOR_RESIZE_X)
                           ? [NSCursor resizeLeftRightCursor]
                           : [NSCursor arrowCursor];
    [self addCursorRect:self.bounds cursor:chosen];
}

- (void)pushMove:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    UcadEvent out;
    memset(&out, 0, sizeof out);
    out.kind = UCAD_EVENT_MOUSE_MOVE;
    out.x = point.x;
    out.y = point.y;
    out.mods = mods_of(event.modifierFlags);
    push_event(self.platform, out);
}

- (void)pushButton:(NSEvent *)event pressed:(int)pressed button:(int)button
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    UcadEvent out;
    memset(&out, 0, sizeof out);
    out.kind = UCAD_EVENT_MOUSE_BUTTON;
    out.x = point.x;
    out.y = point.y;
    out.button = button;
    out.pressed = pressed;
    out.mods = mods_of(event.modifierFlags);
    push_event(self.platform, out);
}

- (void)mouseMoved:(NSEvent *)event
{
    [self pushMove:event];
    [self applyCursor];
}
- (void)mouseDragged:(NSEvent *)event
{
    [self pushMove:event];
    [self applyCursor];
}
- (void)rightMouseDragged:(NSEvent *)event
{
    [self pushMove:event];
    [self applyCursor];
}
- (void)otherMouseDragged:(NSEvent *)event
{
    [self pushMove:event];
    [self applyCursor];
}
- (void)mouseDown:(NSEvent *)event { [self pushButton:event pressed:1 button:0]; }
- (void)mouseUp:(NSEvent *)event { [self pushButton:event pressed:0 button:0]; }
- (void)rightMouseDown:(NSEvent *)event { [self pushButton:event pressed:1 button:1]; }
- (void)rightMouseUp:(NSEvent *)event { [self pushButton:event pressed:0 button:1]; }
- (void)otherMouseDown:(NSEvent *)event { [self pushButton:event pressed:1 button:event.buttonNumber]; }
- (void)otherMouseUp:(NSEvent *)event { [self pushButton:event pressed:0 button:event.buttonNumber]; }

- (void)scrollWheel:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    UcadEvent out;
    memset(&out, 0, sizeof out);
    out.kind = UCAD_EVENT_SCROLL;
    out.x = point.x;
    out.y = point.y;
    out.dx = event.scrollingDeltaX;
    out.dy = event.scrollingDeltaY;
    out.precise = event.hasPreciseScrollingDeltas ? 1 : 0;
    out.mods = mods_of(event.modifierFlags);
    push_event(self.platform, out);
}

- (void)pushKey:(NSEvent *)event pressed:(int)pressed
{
    int key = key_of(event.keyCode);
    int mods = mods_of(event.modifierFlags);
    if (key != UCAD_KEY_NONE) {
        UcadEvent out;
        memset(&out, 0, sizeof out);
        out.kind = UCAD_EVENT_KEY;
        out.key = key;
        out.pressed = pressed;
        out.mods = mods;
        push_event(self.platform, out);
    }
    if (!pressed || key != UCAD_KEY_NONE || (mods & UCAD_MOD_SUPER)) {
        return;
    }
    NSString *chars = event.characters;
    for (NSUInteger i = 0; i < chars.length; i++) {
        unichar ch = [chars characterAtIndex:i];
        if (ch < 32 || ch == 127) {
            continue;
        }
        UcadEvent out;
        memset(&out, 0, sizeof out);
        out.kind = UCAD_EVENT_TEXT;
        out.text = ch;
        out.mods = mods;
        push_event(self.platform, out);
    }
}

- (void)keyDown:(NSEvent *)event { [self pushKey:event pressed:1]; }
- (void)keyUp:(NSEvent *)event { [self pushKey:event pressed:0]; }

@end

@implementation UcadDelegate

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender
{
    (void)sender;
    return NO;
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    if (self.platform) {
        self.platform->running = 0;
        UcadEvent event;
        memset(&event, 0, sizeof event);
        event.kind = UCAD_EVENT_CLOSE;
        push_event(self.platform, event);
    }
}

- (void)menuAction:(id)sender
{
    if (!self.platform || ![sender isKindOfClass:[NSMenuItem class]]) {
        return;
    }
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = UCAD_EVENT_MENU;
    event.key = (int)[(NSMenuItem *)sender tag];
    push_event(self.platform, event);
}

@end

static void top_menu(NSMenu *bar, NSMenu *menu)
{
    NSMenuItem *item = [[NSMenuItem alloc] init];
    [item setSubmenu:menu];
    [bar addItem:item];
    [item release];
    [menu release];
}

static void install_menu(UcadDelegate *delegate)
{
    NSMenu *bar = [[NSMenu alloc] init];

    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"ucad"];
    NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:@"Quit ucad"
                                                  action:@selector(menuAction:)
                                           keyEquivalent:@"q"];
    [quit setTarget:delegate];
    [quit setTag:UCAD_MENU_QUIT];
    [appMenu addItem:quit];
    [quit release];
    top_menu(bar, appMenu);

    top_menu(bar, [[NSMenu alloc] initWithTitle:@"File"]);
    top_menu(bar, [[NSMenu alloc] initWithTitle:@"Edit"]);

    NSMenu *viewMenu = [[NSMenu alloc] initWithTitle:@"View"];
    NSMenuItem *header = [[NSMenuItem alloc] initWithTitle:@"Cards" action:NULL keyEquivalent:@""];
    [header setEnabled:NO];
    [viewMenu addItem:header];
    [header release];
    int count = ucad_card_menu_count();
    for (int i = 0; i < count; i++) {
        const char *utf = ucad_card_menu_title(i);
        NSString *title = utf ? [NSString stringWithUTF8String:utf] : nil;
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title ? title : @""
                                                      action:@selector(menuAction:)
                                               keyEquivalent:@""];
        [item setTarget:delegate];
        [item setTag:ucad_card_menu_kind(i)];
        [viewMenu addItem:item];
        [item release];
    }
    NSMenuItem *statusHeader = [[NSMenuItem alloc] initWithTitle:@"Status" action:NULL keyEquivalent:@""];
    [statusHeader setEnabled:NO];
    [viewMenu addItem:statusHeader];
    [statusHeader release];
    int status_count = ucad_status_menu_count();
    for (int i = 0; i < status_count; i++) {
        const char *status_utf = ucad_status_menu_title(i);
        NSString *statusTitle = status_utf ? [NSString stringWithUTF8String:status_utf] : nil;
        NSMenuItem *statusItem = [[NSMenuItem alloc] initWithTitle:statusTitle ? statusTitle : @""
                                                            action:@selector(menuAction:)
                                                     keyEquivalent:@""];
        [statusItem setTarget:delegate];
        [statusItem setTag:ucad_status_menu_id(i)];
        [statusItem setState:NSControlStateValueOn];
        [viewMenu addItem:statusItem];
        [statusItem release];
    }
    top_menu(bar, viewMenu);

    [NSApp setMainMenu:bar];
    [bar release];
}

double ucad_time_sec(void)
{
    static mach_timebase_info_data_t info;
    static int ready = 0;
    if (!ready) {
        mach_timebase_info(&info);
        ready = 1;
    }
    return (double)mach_absolute_time() * (double)info.numer / (double)info.denom / 1.0e9;
}

int ucad_platform_open(UcadPlatform **out, int width_pt, int height_pt)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    UcadPlatform *platform = calloc(1, sizeof(*platform));
    if (!platform) {
        [pool drain];
        return 0;
    }
    platform->running = 1;
    NSApplication *app = [NSApplication sharedApplication];
    UcadDelegate *delegate = [[UcadDelegate alloc] init];
    delegate.platform = platform;
    platform->delegate = delegate;
    app.delegate = delegate;
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    install_menu(delegate);

    NSRect frame = NSMakeRect(0, 0, width_pt, height_pt);
    NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSWindow *window = [[NSWindow alloc] initWithContentRect:frame
                                                    styleMask:mask
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
    window.title = @"ucad";
    window.releasedWhenClosed = NO;
    window.tabbingMode = NSWindowTabbingModeDisallowed;
    window.backgroundColor = [NSColor colorWithSRGBRed:0x1e / 255.0
                                                 green:0x1e / 255.0
                                                  blue:0x1e / 255.0
                                                 alpha:1.0];
    window.acceptsMouseMovedEvents = YES;
    window.delegate = delegate;

    UcadContentView *view = [[UcadContentView alloc] initWithFrame:frame];
    view.platform = platform;
    view.wantsLayer = YES;
    window.contentView = view;
    platform->window = window;
    platform->view = view;
    platform->native.view = view;
    [view release];

    [app finishLaunching];
    [window center];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:view];
    [app activateIgnoringOtherApps:YES];
    [view publishSize];
    *out = platform;
    [pool drain];
    return 1;
}

void ucad_platform_close(UcadPlatform *platform)
{
    if (!platform) {
        return;
    }
    [platform->window orderOut:nil];
    NSMenu *bar = [NSApp mainMenu];
    for (NSInteger i = 0; bar && i < [bar numberOfItems]; i++) {
        NSMenu *sub = [[bar itemAtIndex:i] submenu];
        for (NSInteger j = 0; sub && j < [sub numberOfItems]; j++) {
            [[sub itemAtIndex:j] setTarget:nil];
        }
    }
    [platform->window release];
    [platform->delegate release];
    free(platform);
}

int ucad_platform_poll(UcadPlatform *platform, UcadEvent *out, int max_events)
{
    @autoreleasepool {
        for (;;) {
            NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                 untilDate:[NSDate distantPast]
                                                    inMode:NSDefaultRunLoopMode
                                                   dequeue:YES];
            if (!event) {
                break;
            }
            [NSApp sendEvent:event];
            [NSApp updateWindows];
        }
    }
    if (!platform->running) {
        return -1;
    }
    int count = 0;
    while (platform->head != platform->tail && count < max_events) {
        out[count++] = platform->events[platform->head];
        platform->head = (platform->head + 1) % UCAD_EVENT_CAP;
    }
    return count;
}

UcadNative *ucad_platform_native(UcadPlatform *platform)
{
    return &platform->native;
}

void ucad_platform_set_cursor(UcadPlatform *platform, int cursor)
{
    if (!platform || platform->cursor == cursor) {
        return;
    }
    platform->cursor = cursor;
    NSCursor *chosen = cursor == UCAD_CURSOR_RESIZE_X ? [NSCursor resizeLeftRightCursor] : [NSCursor arrowCursor];
    [chosen set];
    if (platform->window && platform->view) {
        [platform->window invalidateCursorRectsForView:platform->view];
    }
}

int ucad_platform_set_tags(const char *path, const char *csv)
{
    if (!csv || !csv[0]) {
        return 1;
    }
    if (!path || !path[0]) {
        return 0;
    }
    @autoreleasepool {
        NSString *full = [NSString stringWithUTF8String:path];
        NSString *raw = [NSString stringWithUTF8String:csv];
        if (!full || !raw) {
            return 0;
        }
        NSMutableArray *tags = [NSMutableArray array];
        for (NSString *part in [raw componentsSeparatedByString:@","]) {
            NSString *name =
                [part stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
            if (name.length == 0 || name.length >= 128) {
                continue;
            }
            [tags addObject:name];
        }
        if (tags.count == 0) {
            return 1;
        }
        NSURL *url = [NSURL fileURLWithPath:full];
        NSError *error = nil;
        return [url setResourceValue:tags forKey:NSURLTagNamesKey error:&error] ? 1 : 0;
    }
}

int ucad_platform_tag_text(const char *path, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return 0;
    }
    out[0] = 0;
    if (!path || !path[0]) {
        return 0;
    }
    @autoreleasepool {
        NSString *full = [NSString stringWithUTF8String:path];
        if (!full) {
            return 0;
        }
        NSURL *url = [NSURL fileURLWithPath:full];
        id value = nil;
        NSError *error = nil;
        if (![url getResourceValue:&value forKey:NSURLTagNamesKey error:&error] ||
            ![value isKindOfClass:[NSArray class]]) {
            return 0;
        }
        NSMutableString *joined = [NSMutableString string];
        for (id item in (NSArray *)value) {
            if (![item isKindOfClass:[NSString class]] || [(NSString *)item length] == 0) {
                continue;
            }
            if (joined.length > 0) {
                [joined appendString:@", "];
            }
            [joined appendString:item];
        }
        const char *utf = joined.UTF8String;
        if (!utf) {
            return 0;
        }
        snprintf(out, out_n, "%s", utf);
        return 1;
    }
}

static NSMenu *view_menu(void)
{
    NSMenu *bar = [NSApp mainMenu];
    if (!bar) {
        return nil;
    }
    for (NSInteger i = 0; i < [bar numberOfItems]; i++) {
        NSMenu *sub = [[bar itemAtIndex:i] submenu];
        if (sub && [[sub title] isEqualToString:@"View"]) {
            return sub;
        }
    }
    return nil;
}

void ucad_platform_sync_cards(UcadPlatform *platform, const int *shown, int shown_count)
{
    (void)platform;
    NSMenu *view = view_menu();
    if (!view) {
        return;
    }
    for (NSInteger i = 0; i < [view numberOfItems]; i++) {
        NSMenuItem *item = [view itemAtIndex:i];
        NSInteger tag = [item tag];
        if (tag < UCAD_CARD_STYLE || tag > UCAD_CARD_FILE) {
            continue;
        }
        int on = 0;
        if (shown) {
            for (int s = 0; s < shown_count; s++) {
                if (shown[s] == (int)tag) {
                    on = 1;
                }
            }
        }
        [item setState:on ? NSControlStateValueOn : NSControlStateValueOff];
    }
}

void ucad_platform_sync_status(UcadPlatform *platform, const int *shown, int shown_count)
{
    (void)platform;
    NSMenu *view = view_menu();
    if (!view) {
        return;
    }
    for (NSInteger i = 0; i < [view numberOfItems]; i++) {
        NSMenuItem *item = [view itemAtIndex:i];
        NSInteger tag = [item tag];
        int index = (int)tag - UCAD_MENU_STATUS;
        if (index < 0 || index >= UCAD_STATUS_COUNT) {
            continue;
        }
        int on = shown && index < shown_count && shown[index];
        [item setState:on ? NSControlStateValueOn : NSControlStateValueOff];
    }
}
