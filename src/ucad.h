#ifndef UCAD_H
#define UCAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Logical pixels of one world unit at 100% zoom, before the display scale. */
#define UCAD_REFERENCE_LOGICAL_PX 16.0

typedef struct UcadColor {
    float r, g, b, a;
} UcadColor;

typedef struct UcadRect {
    float x, y, w, h;
    UcadColor color;
} UcadRect;

typedef struct UcadLine {
    float x0, y0, x1, y1;
    UcadColor color;
} UcadLine;

typedef struct UcadGlyph {
    float x, y, w, h;
    float u0, v0, u1, v1;
    UcadColor color;
} UcadGlyph;

typedef struct UcadViewport {
    float x, y, w, h;
} UcadViewport;

/*
 * World space is Y-up. Screen pixels are Y-down, origin at the top-left of
 * the framebuffer. pixels_per_unit is backing pixels per world unit.
 * Targets are what input asks for. The visible view chases them.
 */
typedef struct UcadView {
    double center_x;
    double center_y;
    double pixels_per_unit;
    double target_center_x;
    double target_center_y;
    double target_log_ppu;
} UcadView;

/*
 * Resolution hooks. A mouse notch arrives as a line count. A trackpad arrives
 * as pixels. wheel_pixels_per_line is the conversion between those units.
 */
typedef struct UcadTuning {
    double zoom_per_pixel;
    double wheel_pixels_per_line;
    double pan_gain;
    double smooth_tau_sec;
    double min_pixels_per_unit;
    double max_pixels_per_unit;
    double grid_minor_px;
    int precise_scroll_pans;
} UcadTuning;

typedef enum UcadKey {
    UCAD_KEY_NONE = 0,
    UCAD_KEY_ESCAPE,
    UCAD_KEY_RETURN,
    UCAD_KEY_BACKSPACE,
    UCAD_KEY_LEFT,
    UCAD_KEY_RIGHT,
    UCAD_KEY_SPACE
} UcadKey;

typedef enum UcadEventKind {
    UCAD_EVENT_CLOSE = 1,
    UCAD_EVENT_RESIZE,
    UCAD_EVENT_MOUSE_MOVE,
    UCAD_EVENT_MOUSE_BUTTON,
    UCAD_EVENT_SCROLL,
    UCAD_EVENT_KEY,
    UCAD_EVENT_TEXT
} UcadEventKind;

enum {
    UCAD_MOD_SHIFT = 1,
    UCAD_MOD_CTRL = 2,
    UCAD_MOD_ALT = 4,
    UCAD_MOD_SUPER = 8
};

enum {
    UCAD_SHELL_IGNORED = 0,
    UCAD_SHELL_HANDLED = 1,
    UCAD_SHELL_SUBMIT = 2
};

typedef struct UcadEvent {
    int kind;
    double x, y;
    double dx, dy;
    int button;
    int pressed;
    int precise;
    int key;
    int mods;
    unsigned text;
    uint32_t width_px;
    uint32_t height_px;
    float scale;
} UcadEvent;

typedef struct UcadNative UcadNative;
typedef struct UcadPlatform UcadPlatform;

int ucad_platform_open(UcadPlatform **out, int width_pt, int height_pt);
void ucad_platform_close(UcadPlatform *platform);
int ucad_platform_poll(UcadPlatform *platform, UcadEvent *out, int max_events);
UcadNative *ucad_platform_native(UcadPlatform *platform);
double ucad_time_sec(void);

void ucad_view_init(UcadView *view, double pixels_per_unit);
void ucad_view_screen_to_world(const UcadView *view, UcadViewport vp,
                               double sx, double sy, double *wx, double *wy);
void ucad_view_world_to_screen(const UcadView *view, UcadViewport vp,
                               double wx, double wy, double *sx, double *sy);
void ucad_scroll_to_pixels(const UcadTuning *tune, double dx, double dy, int precise,
                           double *out_dx, double *out_dy);
void ucad_view_zoom_at(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                       double scroll_up_px, const UcadTuning *tune);
void ucad_view_pan_pixels(UcadView *view, double dx_right_px, double dy_up_px,
                          const UcadTuning *tune);
void ucad_view_smooth(UcadView *view, double dt_sec, const UcadTuning *tune);
void ucad_view_set_ppu(UcadView *view, double pixels_per_unit, const UcadTuning *tune);
void ucad_view_set_center(UcadView *view, double x, double y);
void ucad_view_scale_by(UcadView *view, double factor);

void ucad_tuning_default(UcadTuning *tune);
int ucad_tuning_load_file(UcadTuning *tune, const char *path);
int ucad_tuning_load_search(UcadTuning *tune, char *used, size_t used_n);

typedef struct UcadJobs UcadJobs;
UcadJobs *ucad_jobs_create(int workers);
void ucad_jobs_destroy(UcadJobs *jobs);
void ucad_jobs_parallel_for(UcadJobs *jobs, size_t count, size_t grain,
                            void (*fn)(void *ctx, size_t begin, size_t end), void *ctx);

int ucad_font_atlas(uint8_t **pixels, int *width, int *height);
void ucad_font_atlas_free(uint8_t *pixels);
float ucad_text_width(const char *text, float scale);
int ucad_text_glyphs(UcadGlyph *out, int cap, float x, float y, float scale,
                     UcadColor color, const char *text);

typedef struct UcadShell {
    int activity;
    int command_open;
    char command[512];
    int command_len;
    int caret;
    char status[320];
} UcadShell;

typedef struct UcadLayout {
    float scale;
    UcadViewport activity;
    UcadViewport tabs;
    UcadViewport status;
    UcadViewport command;
    UcadViewport viewport;
} UcadLayout;

void ucad_shell_init(UcadShell *shell);
void ucad_layout_build(UcadLayout *layout, float width_px, float height_px, float scale,
                       int command_open);
int ucad_shell_text(UcadShell *shell, unsigned codepoint);
int ucad_shell_key(UcadShell *shell, int key, int pressed);
void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale);
int ucad_shell_activity_at(const UcadLayout *layout, float x, float y);

typedef struct UcadFrame {
    UcadRect *rects;
    int rect_count;
    int rect_cap;
    UcadLine *lines;
    int line_count;
    int line_cap;
    UcadGlyph *glyphs;
    int glyph_count;
    int glyph_cap;
} UcadFrame;

void ucad_frame_reset(UcadFrame *frame);
void ucad_frame_free(UcadFrame *frame);
int ucad_frame_rect(UcadFrame *frame, UcadRect rect);
int ucad_frame_line(UcadFrame *frame, UcadLine line);

void ucad_scene_build(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                      const UcadLayout *layout, const UcadShell *shell,
                      const UcadTuning *tune, double cursor_wx, double cursor_wy,
                      int cursor_inside, double fps, const char *backend);

int ucad_clip_line(float *x0, float *y0, float *x1, float *y1,
                   float xmin, float ymin, float xmax, float ymax);

float ucad_srgb_to_linear(float channel);

typedef struct UcadGpu UcadGpu;

typedef struct UcadGpuInfo {
    char backend[32];
    char device[128];
} UcadGpuInfo;

int ucad_gpu_create(UcadNative *native, UcadGpu **out);
void ucad_gpu_destroy(UcadGpu *gpu);
void ucad_gpu_resize(UcadGpu *gpu, uint32_t width_px, uint32_t height_px, float scale);
int ucad_gpu_begin(UcadGpu *gpu, UcadColor clear);
void ucad_gpu_scissor(UcadGpu *gpu, int x, int y, int w, int h);
void ucad_gpu_rects(UcadGpu *gpu, const UcadRect *rects, int count);
void ucad_gpu_lines(UcadGpu *gpu, const UcadLine *lines, int count);
void ucad_gpu_glyphs(UcadGpu *gpu, const UcadGlyph *glyphs, int count);
void ucad_gpu_end(UcadGpu *gpu);
void ucad_gpu_info(const UcadGpu *gpu, UcadGpuInfo *info);
int ucad_gpu_self_test(void);

typedef struct UcadSpirv {
    uint32_t *words;
    int count;
} UcadSpirv;

int ucad_spirv_quad_vs(UcadSpirv *out);
int ucad_spirv_line_vs(UcadSpirv *out);
int ucad_spirv_solid_fs(UcadSpirv *out);
int ucad_spirv_glyph_fs(UcadSpirv *out);
void ucad_spirv_free(UcadSpirv *module);
int ucad_spirv_valid(const UcadSpirv *module);

int ucad_self_test(void);

#ifdef __cplusplus
}
#endif

#endif
