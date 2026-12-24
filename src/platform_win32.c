#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "ucad.h"
#include "native.h"

#include <windows.h>
#include <windowsx.h>

#include <stdlib.h>
#include <string.h>

enum { UCAD_EVENT_CAP = 1024 };

struct UcadPlatform {
    UcadNative native;
    UcadEvent events[UCAD_EVENT_CAP];
    int head;
    int tail;
    int running;
    HWND window;
    HINSTANCE instance;
    HMENU view_menu;
    int buttons;
    int cursor;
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

static float dpi_scale(HWND window)
{
    UINT dpi = 96;
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (window && user32) {
        typedef UINT(WINAPI * GetDpiFn)(HWND);
        GetDpiFn get_dpi = (GetDpiFn)GetProcAddress(user32, "GetDpiForWindow");
        if (get_dpi) {
            dpi = get_dpi(window);
        }
    }
    if (dpi == 0) {
        dpi = 96;
    }
    return (float)dpi / 96.0f;
}

static int mods_now(void)
{
    int mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) {
        mods |= UCAD_MOD_SHIFT;
    }
    if (GetKeyState(VK_CONTROL) & 0x8000) {
        mods |= UCAD_MOD_CTRL;
    }
    if (GetKeyState(VK_MENU) & 0x8000) {
        mods |= UCAD_MOD_ALT;
    }
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) {
        mods |= UCAD_MOD_SUPER;
    }
    return mods;
}

static void push_resize(UcadPlatform *platform)
{
    RECT rect;
    if (!GetClientRect(platform->window, &rect)) {
        return;
    }
    float scale = dpi_scale(platform->window);
    uint32_t width = (uint32_t)(rect.right - rect.left);
    uint32_t height = (uint32_t)(rect.bottom - rect.top);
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

static void push_pointer(UcadPlatform *platform, int kind, LPARAM lparam, int button, int pressed)
{
    float scale = platform->native.scale > 0.0f ? platform->native.scale : 1.0f;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = kind;
    event.x = (double)GET_X_LPARAM(lparam) / (double)scale;
    event.y = (double)GET_Y_LPARAM(lparam) / (double)scale;
    event.button = button;
    event.pressed = pressed;
    event.mods = mods_now();
    push_event(platform, event);
}

static void push_wheel(UcadPlatform *platform, WPARAM wparam, LPARAM lparam, int horizontal)
{
    POINT point;
    point.x = GET_X_LPARAM(lparam);
    point.y = GET_Y_LPARAM(lparam);
    ScreenToClient(platform->window, &point);
    float scale = platform->native.scale > 0.0f ? platform->native.scale : 1.0f;
    double lines = (double)GET_WHEEL_DELTA_WPARAM(wparam) / 120.0;
    UcadEvent event;
    memset(&event, 0, sizeof event);
    event.kind = UCAD_EVENT_SCROLL;
    event.x = (double)point.x / (double)scale;
    event.y = (double)point.y / (double)scale;
    event.dx = horizontal ? lines : 0.0;
    event.dy = horizontal ? 0.0 : lines;
    event.precise = 0;
    event.mods = mods_now();
    push_event(platform, event);
}

static void on_button(UcadPlatform *platform, int button, int pressed, LPARAM lparam)
{
    if (pressed) {
        platform->buttons |= 1 << button;
        SetCapture(platform->window);
    } else {
        platform->buttons &= ~(1 << button);
        if (platform->buttons == 0) {
            ReleaseCapture();
        }
    }
    push_pointer(platform, UCAD_EVENT_MOUSE_BUTTON, lparam, button, pressed);
}

static int key_of(WPARAM key)
{
    switch (key) {
    case VK_ESCAPE:
        return UCAD_KEY_ESCAPE;
    case VK_RETURN:
        return UCAD_KEY_RETURN;
    case VK_BACK:
        return UCAD_KEY_BACKSPACE;
    case VK_LEFT:
        return UCAD_KEY_LEFT;
    case VK_RIGHT:
        return UCAD_KEY_RIGHT;
    case VK_SPACE:
        return UCAD_KEY_SPACE;
    case VK_TAB:
        return UCAD_KEY_TAB;
    case VK_DELETE:
        return UCAD_KEY_DELETE;
    case VK_UP:
        return UCAD_KEY_UP;
    case VK_DOWN:
        return UCAD_KEY_DOWN;
    default:
        return UCAD_KEY_NONE;
    }
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    UcadPlatform *platform = (UcadPlatform *)GetWindowLongPtrA(window, GWLP_USERDATA);
    if (!platform) {
        return DefWindowProcA(window, message, wparam, lparam);
    }
    switch (message) {
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) {
            push_resize(platform);
        }
        return 0;
    case WM_DPICHANGED: {
        RECT *rect = (RECT *)lparam;
        SetWindowPos(window, NULL, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        push_resize(platform);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            SetCursor(LoadCursor(NULL, platform->cursor == UCAD_CURSOR_RESIZE_X ? IDC_SIZEWE : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        push_pointer(platform, UCAD_EVENT_MOUSE_MOVE, lparam, 0, 0);
        SetCursor(LoadCursor(NULL, platform->cursor == UCAD_CURSOR_RESIZE_X ? IDC_SIZEWE : IDC_ARROW));
        return 0;
    case WM_LBUTTONDOWN:
        on_button(platform, 0, 1, lparam);
        return 0;
    case WM_LBUTTONUP:
        on_button(platform, 0, 0, lparam);
        return 0;
    case WM_RBUTTONDOWN:
        on_button(platform, 1, 1, lparam);
        return 0;
    case WM_RBUTTONUP:
        on_button(platform, 1, 0, lparam);
        return 0;
    case WM_MBUTTONDOWN:
        on_button(platform, 2, 1, lparam);
        return 0;
    case WM_MBUTTONUP:
        on_button(platform, 2, 0, lparam);
        return 0;
    case WM_MOUSEWHEEL:
        push_wheel(platform, wparam, lparam, 0);
        return 0;
    case WM_MOUSEHWHEEL:
        push_wheel(platform, wparam, lparam, 1);
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP: {
        int key = key_of(wparam);
        if (key != UCAD_KEY_NONE) {
            UcadEvent event;
            memset(&event, 0, sizeof event);
            event.kind = UCAD_EVENT_KEY;
            event.key = key;
            event.pressed = message == WM_KEYDOWN;
            event.mods = mods_now();
            push_event(platform, event);
        }
        return 0;
    }
    case WM_CHAR: {
        unsigned code = (unsigned)wparam;
        if (code >= 32 && code != 127 && code != ' ') {
            UcadEvent event;
            memset(&event, 0, sizeof event);
            event.kind = UCAD_EVENT_TEXT;
            event.text = code;
            event.mods = mods_now();
            push_event(platform, event);
        }
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wparam) == 0) {
            int id = LOWORD(wparam);
            if ((id >= UCAD_CARD_STYLE && id <= UCAD_CARD_FILE) ||
                (id >= UCAD_MENU_STATUS && id < UCAD_MENU_STATUS + UCAD_STATUS_COUNT)) {
                UcadEvent event;
                memset(&event, 0, sizeof event);
                event.kind = UCAD_EVENT_MENU;
                event.key = id;
                push_event(platform, event);
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        platform->running = 0;
        {
            UcadEvent event;
            memset(&event, 0, sizeof event);
            event.kind = UCAD_EVENT_CLOSE;
            push_event(platform, event);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

double ucad_time_sec(void)
{
    static LARGE_INTEGER freq;
    static int ready = 0;
    if (!ready) {
        QueryPerformanceFrequency(&freq);
        ready = 1;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)freq.QuadPart;
}

static HMENU build_menu(HMENU *view_out)
{
    HMENU bar = CreateMenu();
    HMENU file_menu = CreatePopupMenu();
    HMENU edit_menu = CreatePopupMenu();
    HMENU view_menu = CreatePopupMenu();
    if (!bar || !file_menu || !edit_menu || !view_menu) {
        if (bar) {
            DestroyMenu(bar);
        }
        if (file_menu) {
            DestroyMenu(file_menu);
        }
        if (edit_menu) {
            DestroyMenu(edit_menu);
        }
        if (view_menu) {
            DestroyMenu(view_menu);
        }
        if (view_out) {
            *view_out = NULL;
        }
        return NULL;
    }
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)file_menu, "File");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)edit_menu, "Edit");
    AppendMenuA(view_menu, MF_DISABLED | MF_GRAYED, 0, "Cards");
    int count = ucad_card_menu_count();
    for (int i = 0; i < count; i++) {
        AppendMenuA(view_menu, MF_STRING, (UINT_PTR)ucad_card_menu_kind(i), ucad_card_menu_title(i));
    }
    AppendMenuA(view_menu, MF_DISABLED | MF_GRAYED, 0, "Status");
    int status_count = ucad_status_menu_count();
    for (int i = 0; i < status_count; i++) {
        AppendMenuA(view_menu, MF_STRING | MF_CHECKED, (UINT_PTR)ucad_status_menu_id(i),
                    ucad_status_menu_title(i));
    }
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)view_menu, "View");
    if (view_out) {
        *view_out = view_menu;
    }
    return bar;
}

int ucad_platform_open(UcadPlatform **out, int width_pt, int height_pt)
{
    HINSTANCE instance = GetModuleHandleA(NULL);
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        typedef BOOL(WINAPI * SetDpiFn)(HANDLE);
        SetDpiFn set_dpi = (SetDpiFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (set_dpi) {
            /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
            set_dpi((HANDLE)(intptr_t)-4);
        }
    }
    UcadPlatform *platform = calloc(1, sizeof(*platform));
    if (!platform) {
        return 0;
    }
    platform->running = 1;
    platform->instance = instance;

    WNDCLASSA cls;
    memset(&cls, 0, sizeof cls);
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.lpszClassName = "ucad";
    cls.hCursor = LoadCursor(NULL, IDC_ARROW);
    cls.hbrBackground = CreateSolidBrush(RGB(0x1e, 0x1e, 0x1e));
    RegisterClassA(&cls);

    float scale = 1.0f;
    if (user32) {
        typedef UINT(WINAPI * GetDpiSysFn)(void);
        GetDpiSysFn get_sys = (GetDpiSysFn)GetProcAddress(user32, "GetDpiForSystem");
        if (get_sys && get_sys() > 0) {
            scale = (float)get_sys() / 96.0f;
        }
    }
    int client_w = (int)((float)width_pt * scale + 0.5f);
    int client_h = (int)((float)height_pt * scale + 0.5f);
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rect;
    rect.left = 0;
    rect.top = 0;
    rect.right = client_w;
    rect.bottom = client_h;
    if (user32) {
        typedef BOOL(WINAPI * AdjustFn)(LPRECT, DWORD, BOOL, DWORD, UINT);
        AdjustFn adjust = (AdjustFn)GetProcAddress(user32, "AdjustWindowRectExForDpi");
        UINT dpi = (UINT)(scale * 96.0f + 0.5f);
        if (!adjust || !adjust(&rect, style, TRUE, 0, dpi)) {
            AdjustWindowRect(&rect, style, TRUE);
        }
    } else {
        AdjustWindowRect(&rect, style, TRUE);
    }
    HMENU menu = build_menu(&platform->view_menu);
    HWND window = CreateWindowExA(0, "ucad", "ucad", style, CW_USEDEFAULT, CW_USEDEFAULT,
                                  rect.right - rect.left, rect.bottom - rect.top, NULL, menu, instance, NULL);
    if (!window) {
        if (menu) {
            DestroyMenu(menu);
        }
        free(platform);
        return 0;
    }
    platform->window = window;
    SetWindowLongPtrA(window, GWLP_USERDATA, (LONG_PTR)platform);
    platform->native.display = instance;
    platform->native.window = (uintptr_t)window;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    push_resize(platform);
    *out = platform;
    return 1;
}

void ucad_platform_close(UcadPlatform *platform)
{
    if (!platform) {
        return;
    }
    if (platform->window) {
        SetWindowLongPtrA(platform->window, GWLP_USERDATA, 0);
        DestroyWindow(platform->window);
    }
    free(platform);
}

int ucad_platform_poll(UcadPlatform *platform, UcadEvent *out, int max_events)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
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
    SetCursor(LoadCursor(NULL, cursor == UCAD_CURSOR_RESIZE_X ? IDC_SIZEWE : IDC_ARROW));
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
    if (!platform || !platform->view_menu) {
        return;
    }
    int count = ucad_card_menu_count();
    for (int i = 0; i < count; i++) {
        int kind = ucad_card_menu_kind(i);
        int on = 0;
        if (shown) {
            for (int s = 0; s < shown_count; s++) {
                if (shown[s] == kind) {
                    on = 1;
                }
            }
        }
        CheckMenuItem(platform->view_menu, (UINT)kind, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    }
}

void ucad_platform_sync_status(UcadPlatform *platform, const int *shown, int shown_count)
{
    if (!platform || !platform->view_menu) {
        return;
    }
    int count = ucad_status_menu_count();
    for (int i = 0; i < count; i++) {
        int on = shown && i < shown_count && shown[i];
        CheckMenuItem(platform->view_menu, (UINT)ucad_status_menu_id(i),
                      MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    }
}
