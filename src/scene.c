#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int grow(void **ptr, int *cap, int need, size_t elem)
{
    if (need <= *cap) {
        return 1;
    }
    int next = *cap > 0 ? *cap : 256;
    while (next < need) {
        next *= 2;
    }
    void *memory = realloc(*ptr, (size_t)next * elem);
    if (!memory) {
        return 0;
    }
    *ptr = memory;
    *cap = next;
    return 1;
}

void ucad_frame_reset(UcadFrame *frame)
{
    frame->rect_count = 0;
    frame->line_count = 0;
    frame->glyph_count = 0;
}

void ucad_frame_free(UcadFrame *frame)
{
    free(frame->rects);
    free(frame->lines);
    free(frame->glyphs);
    memset(frame, 0, sizeof(*frame));
}

int ucad_frame_rect(UcadFrame *frame, UcadRect rect)
{
    if (!grow((void **)&frame->rects, &frame->rect_cap, frame->rect_count + 1, sizeof(UcadRect))) {
        return 0;
    }
    frame->rects[frame->rect_count++] = rect;
    return 1;
}

int ucad_frame_line(UcadFrame *frame, UcadLine line)
{
    if (!grow((void **)&frame->lines, &frame->line_cap, frame->line_count + 1, sizeof(UcadLine))) {
        return 0;
    }
    frame->lines[frame->line_count++] = line;
    return 1;
}

static UcadColor hex(unsigned rgb)
{
    UcadColor color;
    color.r = ucad_srgb_to_linear(((rgb >> 16) & 255) / 255.0f);
    color.g = ucad_srgb_to_linear(((rgb >> 8) & 255) / 255.0f);
    color.b = ucad_srgb_to_linear((rgb & 255) / 255.0f);
    color.a = 1.0f;
    return color;
}

static void fill(UcadFrame *frame, float x, float y, float w, float h, UcadColor color)
{
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    UcadRect rect;
    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;
    rect.color = color;
    ucad_frame_rect(frame, rect);
}

static void text(UcadFrame *frame, float x, float y, float scale, UcadColor color, const char *message)
{
    if (!message || scale <= 0.0f) {
        return;
    }
    int count = (int)strlen(message);
    if (count <= 0) {
        return;
    }
    if (!grow((void **)&frame->glyphs, &frame->glyph_cap, frame->glyph_count + count, sizeof(UcadGlyph))) {
        return;
    }
    int wrote = ucad_text_glyphs(frame->glyphs + frame->glyph_count,
                                 frame->glyph_cap - frame->glyph_count,
                                 x, y, scale, color, message);
    frame->glyph_count += wrote;
}

static double nice_step(double raw)
{
    if (!(raw > 0.0)) {
        return 1.0;
    }
    double exponent = floor(log10(raw));
    double base = pow(10.0, exponent);
    double mantissa = raw / base;
    if (mantissa > 5.0) {
        return base * 10.0;
    }
    if (mantissa > 2.0) {
        return base * 5.0;
    }
    if (mantissa > 1.0) {
        return base * 2.0;
    }
    return base;
}

typedef struct GridFill {
    const UcadView *view;
    UcadViewport viewport;
    UcadLine *lines;
    long origin;
    double step;
    double major;
    int vertical;
    UcadColor minor_color;
    UcadColor major_color;
} GridFill;

static void fill_grid(void *ctx, size_t begin, size_t end)
{
    GridFill *grid = ctx;
    for (size_t i = begin; i < end; i++) {
        double coord = ((double)grid->origin + (double)i) * grid->step;
        double sx = 0.0;
        double sy = 0.0;
        if (grid->vertical) {
            ucad_view_world_to_screen(grid->view, grid->viewport, coord, 0.0, &sx, &sy);
        } else {
            ucad_view_world_to_screen(grid->view, grid->viewport, 0.0, coord, &sx, &sy);
        }
        float snapped = floorf((float)(grid->vertical ? sx : sy)) + 0.5f;
        UcadLine line;
        if (grid->vertical) {
            line.x0 = snapped;
            line.x1 = snapped;
            line.y0 = grid->viewport.y;
            line.y1 = grid->viewport.y + grid->viewport.h;
        } else {
            line.y0 = snapped;
            line.y1 = snapped;
            line.x0 = grid->viewport.x;
            line.x1 = grid->viewport.x + grid->viewport.w;
        }
        double ratio = coord / grid->major;
        int major = fabs(ratio - round(ratio)) < 1.0e-4;
        line.color = major ? grid->major_color : grid->minor_color;
        grid->lines[i] = line;
    }
}

static int reserve_lines(UcadFrame *frame, int count)
{
    if (!grow((void **)&frame->lines, &frame->line_cap, frame->line_count + count, sizeof(UcadLine))) {
        return -1;
    }
    int base = frame->line_count;
    frame->line_count += count;
    return base;
}

static void build_grid(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                       UcadViewport viewport, const UcadTuning *tune)
{
    if (viewport.w < 2.0f || viewport.h < 2.0f || view->pixels_per_unit <= 0.0) {
        return;
    }
    double minor = nice_step(tune->grid_minor_px / view->pixels_per_unit);
    double x_left, y_top, x_right, y_bottom;
    ucad_view_screen_to_world(view, viewport, viewport.x, viewport.y, &x_left, &y_top);
    ucad_view_screen_to_world(view, viewport, viewport.x + viewport.w, viewport.y + viewport.h,
                              &x_right, &y_bottom);
    double xmin = x_left < x_right ? x_left : x_right;
    double xmax = x_left > x_right ? x_left : x_right;
    double ymin = y_top < y_bottom ? y_top : y_bottom;
    double ymax = y_top > y_bottom ? y_top : y_bottom;

    long vx0 = 0, vx1 = -1, hy0 = 0, hy1 = -1;
    for (int guard = 0; guard < 12; guard++) {
        vx0 = (long)floor(xmin / minor);
        vx1 = (long)ceil(xmax / minor);
        hy0 = (long)floor(ymin / minor);
        hy1 = (long)ceil(ymax / minor);
        long count = (vx1 - vx0 + 1) + (hy1 - hy0 + 1);
        if (count < 800) {
            break;
        }
        minor *= 10.0;
    }
    int vertical = (int)(vx1 - vx0 + 1);
    int horizontal = (int)(hy1 - hy0 + 1);
    if (vertical < 0 || horizontal < 0 || vertical + horizontal > 4000) {
        return;
    }
    int base = reserve_lines(frame, vertical + horizontal);
    if (base < 0) {
        return;
    }
    GridFill grid;
    grid.view = view;
    grid.viewport = viewport;
    grid.step = minor;
    grid.major = minor * 10.0;
    grid.minor_color = hex(0x2C2C2C);
    grid.major_color = hex(0x454545);
    grid.vertical = 1;
    grid.origin = vx0;
    grid.lines = frame->lines + base;
    ucad_jobs_parallel_for(jobs, (size_t)vertical, 64, fill_grid, &grid);
    grid.vertical = 0;
    grid.origin = hy0;
    grid.lines = frame->lines + base + vertical;
    ucad_jobs_parallel_for(jobs, (size_t)horizontal, 64, fill_grid, &grid);
}

static void world_segment(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                          double x0, double y0, double x1, double y1, UcadColor color)
{
    double sx0, sy0, sx1, sy1;
    ucad_view_world_to_screen(view, viewport, x0, y0, &sx0, &sy0);
    ucad_view_world_to_screen(view, viewport, x1, y1, &sx1, &sy1);
    float ax = floorf((float)sx0) + 0.5f;
    float ay = floorf((float)sy0) + 0.5f;
    float bx = floorf((float)sx1) + 0.5f;
    float by = floorf((float)sy1) + 0.5f;
    if (!ucad_clip_line(&ax, &ay, &bx, &by, viewport.x, viewport.y,
                        viewport.x + viewport.w, viewport.y + viewport.h)) {
        return;
    }
    UcadLine line;
    line.x0 = ax;
    line.y0 = ay;
    line.x1 = bx;
    line.y1 = by;
    line.color = color;
    ucad_frame_line(frame, line);
}

static float snap_min(float scale)
{
    float px = roundf(scale);
    return px < 1.0f ? 1.0f : px;
}

static void draw_icon(UcadFrame *frame, int index, float x, float y, float size, UcadColor color)
{
    float t = size > 16.0f ? 2.0f : 1.0f;
    if (index == 0) {
        fill(frame, x, y + size * 0.15f, size * 0.72f, size * 0.85f, color);
        fill(frame, x + t, y + size * 0.15f + t, size * 0.72f - 2.0f * t, size * 0.85f - 2.0f * t, hex(0x333333));
        fill(frame, x + size * 0.5f, y, size * 0.5f, size * 0.28f, color);
    } else if (index == 1) {
        for (int i = 0; i < 3; i++) {
            float yy = y + size * (0.18f + 0.28f * (float)i);
            fill(frame, x, yy, size, t, color);
        }
    } else {
        fill(frame, x + size * 0.42f, y, size * 0.16f, size, color);
        fill(frame, x, y + size * 0.42f, size, size * 0.16f, color);
        fill(frame, x + size * 0.28f, y + size * 0.12f, size * 0.18f, size * 0.18f, color);
        fill(frame, x + size * 0.62f, y + size * 0.68f, size * 0.18f, size * 0.18f, color);
    }
}

static void draw_shell(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                       const UcadView *view, double cursor_wx, double cursor_wy,
                       int cursor_inside, double fps, const char *backend)
{
    UcadColor activity = hex(0x333333);
    UcadColor activity_on = hex(0x3C3C3C);
    UcadColor tab_bar = hex(0x252526);
    UcadColor tab_on = hex(0x1E1E1E);
    UcadColor text_dim = hex(0x858585);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor white = hex(0xFFFFFF);
    UcadColor accent = hex(0x007ACC);
    UcadColor command_bg = hex(0x3C3C3C);
    UcadColor border = hex(0x1B1B1B);
    float scale = layout->scale;
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;

    fill(frame, layout->activity.x, layout->activity.y, layout->activity.w, layout->activity.h, activity);
    fill(frame, layout->activity.x + layout->activity.w - 1.0f, layout->activity.y, 1.0f,
         layout->activity.h, border);
    float stride = layout->activity.w;
    float y0 = layout->activity.y + stride * 0.2f;
    float icon = stride * 0.42f;
    for (int i = 0; i < 3; i++) {
        float slot_y = y0 + stride * (float)i;
        if (slot_y + stride > layout->activity.y + layout->activity.h) {
            break;
        }
        if (shell->activity == i) {
            fill(frame, layout->activity.x, slot_y, stride, stride, activity_on);
            fill(frame, layout->activity.x, slot_y, snap_min(scale), stride, white);
        }
        float ix = layout->activity.x + (stride - icon) * 0.5f;
        float iy = slot_y + (stride - icon) * 0.5f;
        draw_icon(frame, i, ix, iy, icon, shell->activity == i ? white : text_dim);
    }

    fill(frame, layout->tabs.x, layout->tabs.y, layout->tabs.w, layout->tabs.h, tab_bar);
    float tab_w = 160.0f * scale;
    if (tab_w > layout->tabs.w) {
        tab_w = layout->tabs.w;
    }
    fill(frame, layout->tabs.x, layout->tabs.y, tab_w, layout->tabs.h, tab_on);
    fill(frame, layout->tabs.x, layout->tabs.y + layout->tabs.h - 1.0f, layout->tabs.w, 1.0f, border);
    if (layout->tabs.h > text_h) {
        text(frame, layout->tabs.x + 12.0f * scale,
             layout->tabs.y + (layout->tabs.h - text_h) * 0.5f,
             text_scale, text_fg, "Drawing 1");
    }

    if (layout->command.h > 0.0f) {
        fill(frame, layout->command.x, layout->command.y, layout->command.w, layout->command.h, command_bg);
        fill(frame, layout->command.x, layout->command.y, layout->command.w, snap_min(scale), accent);
        float ty = layout->command.y + (layout->command.h - text_h) * 0.5f;
        float tx = layout->command.x + 10.0f * scale;
        text(frame, tx, ty, text_scale, text_fg, ":");
        float prompt = ucad_text_width(":", text_scale);
        char shown[sizeof shell->command];
        memcpy(shown, shell->command, sizeof shown);
        text(frame, tx + prompt + 6.0f * scale, ty, text_scale, white, shown);
        int caret = shell->caret;
        if (caret < 0) {
            caret = 0;
        }
        if (caret > shell->command_len) {
            caret = shell->command_len;
        }
        shown[caret] = 0;
        float caret_x = tx + prompt + 6.0f * scale + ucad_text_width(shown, text_scale);
        fill(frame, caret_x, ty, snap_min(scale), text_h, accent);
    }

    fill(frame, layout->status.x, layout->status.y, layout->status.w, layout->status.h, accent);
    float sy = layout->status.y + (layout->status.h - text_h) * 0.5f;
    text(frame, 10.0f * scale, sy, text_scale, white, shell->status);

    char right[160];
    double percent = 100.0 * view->pixels_per_unit / (UCAD_REFERENCE_LOGICAL_PX * (double)scale);
    if (cursor_inside) {
        snprintf(right, sizeof right, "x %.4g   y %.4g   %.4g%%   %s   %.0f fps",
                 cursor_wx, cursor_wy, percent, backend ? backend : "", fps);
    } else {
        snprintf(right, sizeof right, "%.4g%%   %s   %.0f fps", percent, backend ? backend : "", fps);
    }
    float rw = ucad_text_width(right, text_scale);
    text(frame, layout->status.x + layout->status.w - rw - 12.0f * scale, sy, text_scale, white, right);

    if (cursor_inside) {
        double sx, syw;
        ucad_view_world_to_screen(view, layout->viewport, 10.0, 6.0, &sx, &syw);
        if (sx > layout->viewport.x && syw > layout->viewport.y &&
            sx < layout->viewport.x + layout->viewport.w - 40.0f * scale &&
            syw < layout->viewport.y + layout->viewport.h - text_h) {
            text(frame, (float)sx + 4.0f, (float)syw - text_h - 2.0f, text_scale, text_dim, "10,6");
        }
    }
}

void ucad_scene_build(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                      const UcadLayout *layout, const UcadShell *shell,
                      const UcadTuning *tune, double cursor_wx, double cursor_wy,
                      int cursor_inside, double fps, const char *backend)
{
    build_grid(frame, jobs, view, layout->viewport, tune);
    {
        UcadViewport viewport = layout->viewport;
        double origin_x = 0.0;
        double origin_y = 0.0;
        ucad_view_world_to_screen(view, viewport, 0.0, 0.0, &origin_x, &origin_y);
        if (origin_y >= viewport.y && origin_y <= viewport.y + viewport.h) {
            float y = floorf((float)origin_y) + 0.5f;
            UcadLine line;
            line.x0 = viewport.x;
            line.y0 = y;
            line.x1 = viewport.x + viewport.w;
            line.y1 = y;
            line.color = hex(0xC74E4E);
            ucad_frame_line(frame, line);
        }
        if (origin_x >= viewport.x && origin_x <= viewport.x + viewport.w) {
            float x = floorf((float)origin_x) + 0.5f;
            UcadLine line;
            line.x0 = x;
            line.y0 = viewport.y;
            line.x1 = x;
            line.y1 = viewport.y + viewport.h;
            line.color = hex(0x4EC74E);
            ucad_frame_line(frame, line);
        }
    }
    UcadColor paper = hex(0xD4D4D4);
    world_segment(frame, view, layout->viewport, 0.0, 0.0, 10.0, 0.0, paper);
    world_segment(frame, view, layout->viewport, 10.0, 0.0, 10.0, 6.0, paper);
    world_segment(frame, view, layout->viewport, 10.0, 6.0, 0.0, 6.0, paper);
    world_segment(frame, view, layout->viewport, 0.0, 6.0, 0.0, 0.0, paper);
    world_segment(frame, view, layout->viewport, 0.0, 0.0, 10.0, 6.0, hex(0x569CD6));
    draw_shell(frame, layout, shell, view, cursor_wx, cursor_wy, cursor_inside, fps, backend);
}
