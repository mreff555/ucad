#define _POSIX_C_SOURCE 200809L

#include "ucad.h"
#include "native.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#ifdef UCAD_HAS_XI
#include <X11/extensions/XInput2.h>
#endif

#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { UCAD_EVENT_CAP = 1024 };

struct UcadPlatform {
    UcadNative native;
    UcadEvent events[UCAD_EVENT_CAP];
    int head;
    int tail;
    int running;
    Display *display;
    Window window;
    int screen;
    Atom wm_delete;
    Cursor cursor_arrow;
    Cursor cursor_resize;
    int cursor;
#ifdef UCAD_HAS_XI
    int xi_opcode;
    int vscroll;
    int hscroll;
    int v_relative;
    int h_relative;
    double v_increment;
    double h_increment;
    double v_last;
    double h_last;
    int v_have;
    int h_have;
#endif
};

static void push_event(UcadPlatform *platform, UcadEvent event)
{
    int next = (platform->tail + 1) % UCAD_EVENT_CAP;
    if (next == platform->head) {
        return;
    }
    platform->events[platform->tail] = event;
    platform->tail = next;
}

static float display_scale(Display *display, int screen)
{
    int px = DisplayWidth(display, screen);
    int mm = DisplayWidthMM(display, screen);
    float scale = 1.0f;
    if (px > 0 && mm > 0) {
        scale = (float)px / (float)mm * 25.4f / 96.0f;
    }
    if (scale < 1.0f) {
        scale = 1.0f;
    }
    if (scale > 3.0f) {
        scale = 3.0f;
    }
    return scale;
}

static int mods_of(unsigned state)
{
    int mods = 0;
    if (state & ShiftMask) {
        mods |= UCAD_MOD_SHIFT;
    }
    if (state & ControlMask) {
        mods |= UCAD_MOD_CTRL;
    }
    if (state & Mod1Mask) {
        mods |= UCAD_MOD_ALT;
    }
    if (state & Mod4Mask) {
        mods |= UCAD_MOD_SUPER;
    }
    return mods;
}

static int key_of(KeySym sym)
{
    switch (sym) {
    case XK_Escape:
        return UCAD_KEY_ESCAPE;
    case XK_Return:
    case XK_KP_Enter:
        return UCAD_KEY_RETURN;
    case XK_BackSpace:
        return UCAD_KEY_BACKSPACE;
    case XK_Left:
        return UCAD_KEY_LEFT;
    case XK_Right:
        return UCAD_KEY_RIGHT;
    case XK_space:
        return UCAD_KEY_SPACE;
    case XK_Tab:
        return UCAD_KEY_TAB;
    case XK_Delete:
    case XK_KP_Delete:
        return UCAD_KEY_DELETE;
    case XK_Up:
    case XK_KP_Up:
        return UCAD_KEY_UP;
    case XK_Down:
    case XK_KP_Down:
        return UCAD_KEY_DOWN;
    default:
        return UCAD_KEY_NONE;
    }
}

static void push_resize(UcadPlatform *platform, uint32_t width_px, uint32_t height_px)
{
    platform->native.width_px = width_px;
    platform->native.height_px = height_px;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = UCAD_EVENT_RESIZE;
    event.width_px = width_px;
    event.height_px = height_px;
    event.scale = platform->native.scale;
    push_event(platform, event);
}

static void push_pointer(UcadPlatform *platform, int kind, double px, double py, int button, int pressed,
                         int mods)
{
    float scale = platform->native.scale > 0.0f ? platform->native.scale : 1.0f;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = kind;
    event.x = px / (double)scale;
    event.y = py / (double)scale;
    event.button = button;
    event.pressed = pressed;
    event.mods = mods;
    push_event(platform, event);
}

static void push_scroll_lines(UcadPlatform *platform, double px, double py, double dx, double dy, int mods)
{
    float scale = platform->native.scale > 0.0f ? platform->native.scale : 1.0f;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = UCAD_EVENT_SCROLL;
    event.x = px / (double)scale;
    event.y = py / (double)scale;
    event.dx = dx;
    event.dy = dy;
    event.precise = 0;
    event.mods = mods;
    push_event(platform, event);
}

static void on_button(UcadPlatform *platform, int button, int pressed, double px, double py, int mods)
{
    /* Buttons 4..7 are wheel notches: up, down, left, right. Positive dy is scroll-up. */
    if (button == 4) {
        push_scroll_lines(platform, px, py, 0.0, 1.0, mods);
        return;
    }
    if (button == 5) {
        push_scroll_lines(platform, px, py, 0.0, -1.0, mods);
        return;
    }
    if (button == 6) {
        push_scroll_lines(platform, px, py, -1.0, 0.0, mods);
        return;
    }
    if (button == 7) {
        push_scroll_lines(platform, px, py, 1.0, 0.0, mods);
        return;
    }
    int index = 0;
    if (button == 2) {
        index = 2;
    } else if (button == 3) {
        index = 1;
    } else if (button != 1) {
        return;
    }
    push_pointer(platform, UCAD_EVENT_MOUSE_BUTTON, px, py, index, pressed, mods);
}

static void on_key(UcadPlatform *platform, XKeyEvent *key, int pressed)
{
    KeySym sym = XLookupKeysym(key, 0);
    int mapped = key_of(sym);
    int mods = mods_of(key->state);
    if (mapped != UCAD_KEY_NONE) {
        UcadEvent event;
        memset(&event, 0, sizeof event);
        event.kind = UCAD_EVENT_KEY;
        event.key = mapped;
        event.pressed = pressed;
        event.mods = mods;
        push_event(platform, event);
    }
    if (!pressed || mapped != UCAD_KEY_NONE || (mods & UCAD_MOD_CTRL)) {
        return;
    }
    char buf[8];
    int n = XLookupString(key, buf, (int)sizeof buf, NULL, NULL);
    for (int i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        if (ch < 32 || ch == 127) {
            continue;
        }
        UcadEvent event;
        memset(&event, 0, sizeof event);
        event.kind = UCAD_EVENT_TEXT;
        event.text = ch;
        event.mods = mods;
        push_event(platform, event);
    }
}

#ifdef UCAD_HAS_XI
static void read_scroll_class(UcadPlatform *platform, Display *display)
{
    platform->vscroll = -1;
    platform->hscroll = -1;
    int count = 0;
    XIDeviceInfo *info = XIQueryDevice(display, XIAllMasterDevices, &count);
    if (!info) {
        return;
    }
    for (int i = 0; i < count && platform->vscroll < 0; i++) {
        int v_mode = XIModeRelative;
        int h_mode = XIModeRelative;
        int v_num = -1;
        int h_num = -1;
        double v_inc = 1.0;
        double h_inc = 1.0;
        for (int c = 0; c < info[i].num_classes; c++) {
            XIAnyClassInfo *any = info[i].classes[c];
            if (any->type != XIScrollClass) {
                continue;
            }
            XIScrollClassInfo *scroll = (XIScrollClassInfo *)any;
            if (scroll->scroll_type == XIScrollTypeVertical && v_num < 0) {
                v_num = scroll->number;
                v_inc = scroll->increment != 0.0 ? scroll->increment : 1.0;
            } else if (scroll->scroll_type == XIScrollTypeHorizontal && h_num < 0) {
                h_num = scroll->number;
                h_inc = scroll->increment != 0.0 ? scroll->increment : 1.0;
            }
        }
        for (int c = 0; c < info[i].num_classes; c++) {
            XIAnyClassInfo *any = info[i].classes[c];
            if (any->type != XIValuatorClass) {
                continue;
            }
            XIValuatorClassInfo *valuator = (XIValuatorClassInfo *)any;
            if (valuator->number == v_num) {
                v_mode = valuator->mode;
            }
            if (valuator->number == h_num) {
                h_mode = valuator->mode;
            }
        }
        if (v_num >= 0 || h_num >= 0) {
            platform->vscroll = v_num;
            platform->hscroll = h_num;
            platform->v_relative = v_mode == XIModeRelative;
            platform->h_relative = h_mode == XIModeRelative;
            platform->v_increment = v_inc;
            platform->h_increment = h_inc;
        }
    }
    XIFreeDeviceInfo(info);
}

static void on_xi_motion(UcadPlatform *platform, XIDeviceEvent *dev)
{
    if (platform->vscroll < 0 && platform->hscroll < 0) {
        return;
    }
    double dx = 0.0;
    double dy = 0.0;
    int seen = 0;
    int n = 0;
    int nbits = dev->valuators.mask_len * 8;
    for (int i = 0; i < nbits; i++) {
        if (!XIMaskIsSet(dev->valuators.mask, i)) {
            continue;
        }
        double value = dev->valuators.values[n++];
        if (i == platform->vscroll) {
            double delta = value;
            if (!platform->v_relative) {
                delta = platform->v_have ? value - platform->v_last : 0.0;
                platform->v_last = value;
                platform->v_have = 1;
            }
            /* Positive vertical valuator is scroll-down. Positive dy is scroll-up. */
            dy -= delta / platform->v_increment;
            seen = 1;
        } else if (i == platform->hscroll) {
            double delta = value;
            if (!platform->h_relative) {
                delta = platform->h_have ? value - platform->h_last : 0.0;
                platform->h_last = value;
                platform->h_have = 1;
            }
            dx += delta / platform->h_increment;
            seen = 1;
        }
    }
    if (seen && (dx != 0.0 || dy != 0.0)) {
        push_scroll_lines(platform, dev->event_x, dev->event_y, dx, dy, mods_of((unsigned)dev->mods.effective));
    }
}
#endif

static void handle_event(UcadPlatform *platform, XEvent *event)
{
#ifdef UCAD_HAS_XI
    if (event->type == GenericEvent) {
        XGenericEventCookie *cookie = &event->xcookie;
        if (XGetEventData(platform->display, cookie) && cookie->extension == platform->xi_opcode &&
            cookie->evtype == XI_Motion) {
            on_xi_motion(platform, cookie->data);
        }
        XFreeEventData(platform->display, cookie);
        return;
    }
#endif
    if (event->type == ConfigureNotify) {
        if (event->xconfigure.window == platform->window) {
            push_resize(platform, (uint32_t)event->xconfigure.width, (uint32_t)event->xconfigure.height);
        }
    } else if (event->type == MotionNotify) {
        push_pointer(platform, UCAD_EVENT_MOUSE_MOVE, event->xmotion.x, event->xmotion.y, 0, 0,
                     mods_of(event->xmotion.state));
    } else if (event->type == ButtonPress || event->type == ButtonRelease) {
        int scroll_class = 0;
#ifdef UCAD_HAS_XI
        scroll_class = platform->vscroll >= 0 || platform->hscroll >= 0;
#endif
        int button = event->xbutton.button;
        if (scroll_class && button >= 4 && button <= 7) {
            return;
        }
        on_button(platform, button, event->type == ButtonPress, event->xbutton.x, event->xbutton.y,
                  mods_of(event->xbutton.state));
    } else if (event->type == KeyPress || event->type == KeyRelease) {
        on_key(platform, &event->xkey, event->type == KeyPress);
    } else if (event->type == ClientMessage && (Atom)event->xclient.data.l[0] == platform->wm_delete) {
        platform->running = 0;
        UcadEvent close_event;
        memset(&close_event, 0, sizeof close_event);
        close_event.kind = UCAD_EVENT_CLOSE;
        push_event(platform, close_event);
    }
}

double ucad_time_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1.0e9;
}

int ucad_platform_open(UcadPlatform **out, int width_pt, int height_pt)
{
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        return 0;
    }
    UcadPlatform *platform = calloc(1, sizeof(*platform));
    if (!platform) {
        XCloseDisplay(display);
        return 0;
    }
    platform->running = 1;
    platform->display = display;
    platform->screen = DefaultScreen(display);
    float scale = display_scale(display, platform->screen);
    int width_px = (int)((float)width_pt * scale + 0.5f);
    int height_px = (int)((float)height_pt * scale + 0.5f);
    if (width_px < 1) {
        width_px = 1;
    }
    if (height_px < 1) {
        height_px = 1;
    }
    XSetWindowAttributes attr;
    memset(&attr, 0, sizeof attr);
    attr.background_pixel = 0x1e1e1e;
    attr.event_mask = StructureNotifyMask | ExposureMask | KeyPressMask | KeyReleaseMask |
                      ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    platform->window = XCreateWindow(display, RootWindow(display, platform->screen), 0, 0,
                                     (unsigned)width_px, (unsigned)height_px, 0, CopyFromParent, InputOutput,
                                     CopyFromParent, CWBackPixel | CWEventMask, &attr);
    XStoreName(display, platform->window, "ucad");
    platform->wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, platform->window, &platform->wm_delete, 1);
    XWMHints *hints = XAllocWMHints();
    if (hints) {
        hints->flags = InputHint;
        hints->input = True;
        XSetWMHints(display, platform->window, hints);
        XFree(hints);
    }
    platform->cursor_arrow = XCreateFontCursor(display, XC_left_ptr);
    platform->cursor_resize = XCreateFontCursor(display, XC_sb_h_double_arrow);
    platform->native.display = display;
    platform->native.window = (uintptr_t)platform->window;
    platform->native.scale = scale;
    platform->native.width_px = (uint32_t)width_px;
    platform->native.height_px = (uint32_t)height_px;
#ifdef UCAD_HAS_XI
    platform->vscroll = -1;
    platform->hscroll = -1;
    int event_base = 0;
    int error_base = 0;
    if (XQueryExtension(display, "XInputExtension", &platform->xi_opcode, &event_base, &error_base)) {
        int major = 2;
        int minor = 0;
        if (XIQueryVersion(display, &major, &minor) == Success) {
            unsigned char mask_bits[XIMaskLen(XI_LASTEVENT)];
            memset(mask_bits, 0, sizeof mask_bits);
            XISetMask(mask_bits, XI_Motion);
            XIEventMask mask;
            mask.deviceid = XIAllMasterDevices;
            mask.mask_len = sizeof mask_bits;
            mask.mask = mask_bits;
            XISelectEvents(display, platform->window, &mask, 1);
            read_scroll_class(platform, display);
        }
    }
#endif
    XMapWindow(display, platform->window);
    XFlush(display);
    *out = platform;
    return 1;
}

void ucad_platform_close(UcadPlatform *platform)
{
    if (!platform) {
        return;
    }
    if (platform->display) {
        if (platform->cursor_arrow) {
            XFreeCursor(platform->display, platform->cursor_arrow);
        }
        if (platform->cursor_resize) {
            XFreeCursor(platform->display, platform->cursor_resize);
        }
        if (platform->window) {
            XDestroyWindow(platform->display, platform->window);
        }
        XCloseDisplay(platform->display);
    }
    free(platform);
}

int ucad_platform_poll(UcadPlatform *platform, UcadEvent *out, int max_events)
{
    while (XPending(platform->display)) {
        XEvent event;
        XNextEvent(platform->display, &event);
        handle_event(platform, &event);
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
    if (!platform || !platform->display || !platform->window || platform->cursor == cursor) {
        return;
    }
    platform->cursor = cursor;
    Cursor chosen = cursor == UCAD_CURSOR_RESIZE_X ? platform->cursor_resize : platform->cursor_arrow;
    if (chosen) {
        XDefineCursor(platform->display, platform->window, chosen);
        XFlush(platform->display);
    }
}

int ucad_platform_set_tags(const char *path, const char *csv)
{
    (void)path;
    if (!csv || !csv[0]) {
        return 1;
    }
    return 0;
}

int ucad_platform_tag_text(const char *path, char *out, size_t out_n)
{
    (void)path;
    if (out && out_n > 0) {
        out[0] = 0;
    }
    return 0;
}

void ucad_platform_sync_cards(UcadPlatform *platform, const int *shown, int shown_count)
{
    /* X11 has no menu bar. The shell still opens and closes cards. */
    (void)platform;
    (void)shown;
    (void)shown_count;
}

void ucad_platform_sync_status(UcadPlatform *platform, const int *shown, int shown_count)
{
    /* X11 has no menu bar. The shell still shows and hides status readouts. */
    (void)platform;
    (void)shown;
    (void)shown_count;
}
