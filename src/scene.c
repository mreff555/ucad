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
    frame->tri_count = 0;
    frame->mask_count = 0;
    frame->mask_span_count = 0;
    frame->chrome_line = 0;
    frame->chrome_tri = 0;
    frame->overlay_rect = -1;
    frame->overlay_line = -1;
    frame->overlay_tri = -1;
    frame->overlay_glyph = -1;
}

void ucad_frame_free(UcadFrame *frame)
{
    free(frame->rects);
    free(frame->lines);
    free(frame->glyphs);
    free(frame->tris);
    free(frame->masks);
    free(frame->mask_spans);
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

int ucad_frame_tri(UcadFrame *frame, UcadTri tri)
{
    if (!grow((void **)&frame->tris, &frame->tri_cap, frame->tri_count + 1, sizeof(UcadTri))) {
        return 0;
    }
    frame->tris[frame->tri_count++] = tri;
    return 1;
}

int ucad_frame_mask(UcadFrame *frame, UcadTri tri, int after_line)
{
    if (!frame) {
        return 0;
    }
    if (after_line < 0) {
        after_line = 0;
    }
    if (!grow((void **)&frame->masks, &frame->mask_cap, frame->mask_count + 1, sizeof(UcadTri))) {
        return 0;
    }
    int tri_index = frame->mask_count;
    frame->masks[frame->mask_count++] = tri;
    if (frame->mask_span_count > 0) {
        UcadMask *last = &frame->mask_spans[frame->mask_span_count - 1];
        if (last->after_line == after_line && last->tri0 + last->ntri == tri_index) {
            last->ntri++;
            return 1;
        }
    }
    if (!grow((void **)&frame->mask_spans, &frame->mask_span_cap, frame->mask_span_count + 1,
              sizeof(UcadMask))) {
        return 0;
    }
    UcadMask span;
    span.after_line = after_line;
    span.tri0 = tri_index;
    span.ntri = 1;
    frame->mask_spans[frame->mask_span_count++] = span;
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

/* Card rows move, and their strokes are ordinary lines. This keeps a field
   that has scrolled to the column edge from painting past that edge. */
static int g_ui_clip = 0;
static float g_ui_x0 = 0.0f;
static float g_ui_y0 = 0.0f;
static float g_ui_x1 = 0.0f;
static float g_ui_y1 = 0.0f;

static void ui_clip_begin(float x0, float y0, float x1, float y1)
{
    if (x1 < x0) {
        float swap = x0;
        x0 = x1;
        x1 = swap;
    }
    if (y1 < y0) {
        float swap = y0;
        y0 = y1;
        y1 = swap;
    }
    g_ui_clip = 1;
    g_ui_x0 = x0;
    g_ui_y0 = y0;
    g_ui_x1 = x1;
    g_ui_y1 = y1;
}

static void ui_clip_end(void)
{
    g_ui_clip = 0;
}

static int ui_point_in(float x, float y)
{
    return x >= g_ui_x0 && x <= g_ui_x1 && y >= g_ui_y0 && y <= g_ui_y1;
}

static void fill(UcadFrame *frame, float x, float y, float w, float h, UcadColor color)
{
    if (g_ui_clip) {
        float x1 = x + w;
        float y1 = y + h;
        if (x < g_ui_x0) {
            x = g_ui_x0;
        }
        if (y < g_ui_y0) {
            y = g_ui_y0;
        }
        if (x1 > g_ui_x1) {
            x1 = g_ui_x1;
        }
        if (y1 > g_ui_y1) {
            y1 = g_ui_y1;
        }
        w = x1 - x;
        h = y1 - y;
    }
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

void ucad_frame_text(UcadFrame *frame, float x, float y, float scale, UcadColor color, const char *message)
{
    ucad_frame_text_rotated(frame, x, y, scale, 0.0f, 1.0f, 0.0f, color, message);
}

void ucad_frame_text_rotated(UcadFrame *frame, float x, float y, float scale, float angle,
                             float x_factor, float shear, UcadColor color, const char *message)
{
    if (!frame || !message || scale <= 0.0f) {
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
    if (!(x_factor > 0.0f)) {
        x_factor = 1.0f;
    }
    float pivot_x = x;
    float pivot_y = y + 8.0f * scale;
    float c = cosf(angle);
    float s = sinf(angle);
    for (int i = 0; i < wrote; i++) {
        UcadGlyph *glyph = &frame->glyphs[frame->glyph_count + i];
        float dx = (glyph->x - pivot_x) * x_factor;
        float dy = glyph->y - pivot_y;
        glyph->x = pivot_x + c * dx + s * dy;
        glyph->y = pivot_y - s * dx + c * dy;
        glyph->w *= x_factor;
        glyph->angle = angle;
        glyph->shear = shear;
    }
    int kept = 0;
    for (int i = 0; i < wrote; i++) {
        UcadGlyph glyph = frame->glyphs[frame->glyph_count + i];
        if (g_ui_clip && (glyph.x < g_ui_x0 - 0.5f || glyph.x + glyph.w > g_ui_x1 + 0.5f ||
                          glyph.y < g_ui_y0 - 0.5f || glyph.y + glyph.h > g_ui_y1 + 0.5f)) {
            continue;
        }
        frame->glyphs[frame->glyph_count + kept] = glyph;
        kept++;
    }
    frame->glyph_count += kept;
}

static void text(UcadFrame *frame, float x, float y, float scale, UcadColor color, const char *message)
{
    ucad_frame_text(frame, x, y, scale, color, message);
}

static void text_box(UcadFrame *frame, float x, float y, float scale, UcadColor color, const char *message,
                     float x0, float y0, float x1, float y1)
{
    if (!frame || !message) {
        return;
    }
    int before = frame->glyph_count;
    text(frame, x, y, scale, color, message);
    int kept = before;
    for (int i = before; i < frame->glyph_count; i++) {
        UcadGlyph glyph = frame->glyphs[i];
        if (glyph.x >= x0 - 0.5f && glyph.x + glyph.w <= x1 + 0.5f && glyph.y >= y0 - 0.5f &&
            glyph.y + glyph.h <= y1 + 0.5f) {
            frame->glyphs[kept++] = glyph;
        }
    }
    frame->glyph_count = kept;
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

static UcadColor grid_shade(unsigned full, int intensity)
{
    if (intensity < 0) {
        intensity = 0;
    }
    if (intensity > 100) {
        intensity = 100;
    }
    int fr = (int)((full >> 16) & 255);
    int fg = (int)((full >> 8) & 255);
    int fb = (int)(full & 255);
    int r = 0x1E + (fr - 0x1E) * intensity / 100;
    int g = 0x1E + (fg - 0x1E) * intensity / 100;
    int b = 0x1E + (fb - 0x1E) * intensity / 100;
    return hex(((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b);
}

static void build_grid(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                       UcadViewport viewport, const UcadTuning *tune, int intensity)
{
    if (intensity <= 0 || viewport.w < 2.0f || viewport.h < 2.0f || view->pixels_per_unit <= 0.0) {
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
    grid.minor_color = grid_shade(0x2C2C2C, intensity);
    grid.major_color = grid_shade(0x454545, intensity);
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

static void world_circle(UcadFrame *frame, const UcadView *view, UcadViewport viewport, double cx, double cy,
                         double radius, UcadColor color)
{
    const int steps = 48;
    double prev_x = 0.0;
    double prev_y = 0.0;
    if (!(radius > 0.0) || !isfinite(radius) || !isfinite(cx) || !isfinite(cy)) {
        return;
    }
    prev_x = cx + radius;
    prev_y = cy;
    for (int i = 1; i <= steps; i++) {
        double ang = (double)i * (2.0 * 3.141592653589793 / (double)steps);
        double x = cx + cos(ang) * radius;
        double y = cy + sin(ang) * radius;
        world_segment(frame, view, viewport, prev_x, prev_y, x, y, color);
        prev_x = x;
        prev_y = y;
    }
}

static void preview_circle(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                           const UcadDrawing *drawing, const UcadShell *shell, double aim_x, double aim_y,
                           UcadColor color)
{
    double cx = shell->draw_x;
    double cy = shell->draw_y;
    double radius = 0.0;
    if (shell->draw_points < 1) {
        return;
    }
    if (shell->circle_kind == UCAD_CIRCLE_3P && shell->draw_points == 1) {
        world_segment(frame, view, viewport, shell->draw_x, shell->draw_y, aim_x, aim_y, color);
        return;
    }
    if (shell->circle_kind == UCAD_CIRCLE_2P) {
        radius = hypot(aim_x - shell->draw_x0, aim_y - shell->draw_y0) * 0.5;
        cx = (shell->draw_x0 + aim_x) * 0.5;
        cy = (shell->draw_y0 + aim_y) * 0.5;
    } else if (shell->circle_kind == UCAD_CIRCLE_3P) {
        if (shell->draw_points < 2 ||
            !ucad_circle_through(shell->draw_x0, shell->draw_y0, shell->circle_x, shell->circle_y, aim_x, aim_y, &cx,
                                 &cy, &radius)) {
            return;
        }
    } else if (shell->circle_kind == UCAD_CIRCLE_TTR) {
        double pad = 0.0;
        if (shell->draw_points < 2) {
            return;
        }
        radius = hypot(aim_x - shell->draw_x, aim_y - shell->draw_y);
        if (view->pixels_per_unit > 0.0) {
            pad = 10.0 / view->pixels_per_unit;
        }
        if (ucad_circle_tangent(drawing, shell->draw_x0, shell->draw_y0, shell->draw_x, shell->draw_y, radius, pad,
                                &cx, &cy) != 1) {
            return;
        }
    } else {
        radius = hypot(aim_x - shell->draw_x, aim_y - shell->draw_y);
        if (shell->circle_kind == UCAD_CIRCLE_DIAMETER) {
            radius *= 0.5;
        }
    }
    world_circle(frame, view, viewport, cx, cy, radius, color);
}

static double wrap_arc(double angle)
{
    const double turn = 2.0 * 3.141592653589793;
    if (!isfinite(angle)) {
        return 0.0;
    }
    angle = fmod(angle, turn);
    if (angle < 0.0) {
        angle += turn;
    }
    if (!(angle < turn)) {
        angle = 0.0;
    }
    return angle;
}

static void world_arc(UcadFrame *frame, const UcadView *view, UcadViewport viewport, double cx, double cy,
                      double radius, double a0, double a1, UcadColor color)
{
    const double turn = 2.0 * 3.141592653589793;
    double sweep = a1 - a0;
    int steps = 8;
    if (!(radius > 0.0) || !isfinite(radius) || !isfinite(cx) || !isfinite(cy) || !isfinite(a0) || !isfinite(a1)) {
        return;
    }
    sweep = fmod(sweep, turn);
    if (sweep < 0.0) {
        sweep += turn;
    }
    if (!(sweep > 1.0e-6)) {
        return;
    }
    steps = (int)(48.0 * sweep / turn);
    if (steps < 8) {
        steps = 8;
    }
    if (steps > 48) {
        steps = 48;
    }
    double prev_x = cx + cos(a0) * radius;
    double prev_y = cy + sin(a0) * radius;
    for (int i = 1; i <= steps; i++) {
        double ang = a0 + sweep * ((double)i / (double)steps);
        double x = cx + cos(ang) * radius;
        double y = cy + sin(ang) * radius;
        world_segment(frame, view, viewport, prev_x, prev_y, x, y, color);
        prev_x = x;
        prev_y = y;
    }
}

static void preview_arc(UcadFrame *frame, const UcadView *view, UcadViewport viewport, const UcadShell *shell,
                        double aim_x, double aim_y, UcadColor color)
{
    if (!shell || shell->draw_points < 1) {
        return;
    }
    if (shell->circle_kind == UCAD_ARC_3P) {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double amid = 0.0;
        double a2 = 0.0;
        double start = 0.0;
        double end = 0.0;
        if (shell->draw_points == 1) {
            world_segment(frame, view, viewport, shell->draw_x, shell->draw_y, aim_x, aim_y, color);
            return;
        }
        if (!ucad_circle_through(shell->draw_x0, shell->draw_y0, shell->circle_x, shell->circle_y, aim_x, aim_y, &cx,
                                 &cy, &radius)) {
            return;
        }
        a0 = atan2(shell->draw_y0 - cy, shell->draw_x0 - cx);
        amid = atan2(shell->circle_y - cy, shell->circle_x - cx);
        a2 = atan2(aim_y - cy, aim_x - cx);
        start = a0;
        end = a2;
        if (wrap_arc(amid - a0) > wrap_arc(a2 - a0)) {
            start = a2;
            end = a0;
        }
        world_arc(frame, view, viewport, cx, cy, radius, start, end, color);
        return;
    }
    if (shell->circle_kind == UCAD_ARC_CSE && shell->draw_points == 1) {
        world_segment(frame, view, viewport, shell->draw_x, shell->draw_y, aim_x, aim_y, color);
        return;
    }
    if (shell->circle_kind == UCAD_ARC_SCE && shell->draw_points <= 1) {
        world_segment(frame, view, viewport, shell->draw_x, shell->draw_y, aim_x, aim_y, color);
        return;
    }
    {
        double cx = shell->circle_x;
        double cy = shell->circle_y;
        double sx = shell->draw_x0;
        double sy = shell->draw_y0;
        double radius = 0.0;
        if (shell->circle_kind == UCAD_ARC_CSE) {
            cx = shell->draw_x0;
            cy = shell->draw_y0;
            sx = shell->circle_x;
            sy = shell->circle_y;
        }
        radius = hypot(sx - cx, sy - cy);
        if (!(radius > 0.0)) {
            return;
        }
        world_arc(frame, view, viewport, cx, cy, radius, atan2(sy - cy, sx - cx), atan2(aim_y - cy, aim_x - cx),
                  color);
    }
}

/* Snap an arc dimension's placement onto the nearer end of the sweep. */
static void clamp_radial_aim(const UcadShell *shell, double *x, double *y)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double ang = 0.0;
    double span = 0.0;
    double d0 = 0.0;
    double d1 = 0.0;
    double use = 0.0;
    const double turn = 2.0 * 3.141592653589793;
    if (!shell || (shell->dim_radial != 1 && shell->dim_radial != 2) || shell->dim_lock != 1) {
        return;
    }
    cx = shell->pick_x;
    cy = shell->pick_y;
    radius = hypot(shell->circle_x - cx, shell->circle_y - cy);
    if (!(radius > 0.0) || !isfinite(*x) || !isfinite(*y)) {
        return;
    }
    ang = atan2(*y - cy, *x - cx);
    span = shell->dim_ay - shell->dim_ax;
    if (!(span > 0.0) || wrap_arc(ang - shell->dim_ax) <= span + 1.0e-9) {
        return;
    }
    d0 = wrap_arc(ang - shell->dim_ax);
    if (d0 > turn * 0.5) {
        d0 = turn - d0;
    }
    d1 = wrap_arc(ang - shell->dim_ay);
    if (d1 > turn * 0.5) {
        d1 = turn - d1;
    }
    use = d0 <= d1 ? shell->dim_ax : shell->dim_ay;
    *x = cx + cos(use) * radius;
    *y = cy + sin(use) * radius;
}

static void draw_band_label(UcadFrame *frame, const UcadView *view, UcadViewport viewport, double x0, double y0,
                            double x1, double y1, const char *message, float ui_scale)
{
    if (!frame || !view || !message || !message[0]) {
        return;
    }
    double sx0 = 0.0;
    double sy0 = 0.0;
    double sx1 = 0.0;
    double sy1 = 0.0;
    ucad_view_world_to_screen(view, viewport, x0, y0, &sx0, &sy0);
    ucad_view_world_to_screen(view, viewport, x1, y1, &sx1, &sy1);
    double dx = sx1 - sx0;
    double dy = sy1 - sy0;
    double span = hypot(dx, dy);
    if (!(ui_scale > 0.0f)) {
        ui_scale = 1.0f;
    }
    /* Same size as the status line. */
    float scale = 2.0f * ui_scale;
    float tw = ucad_text_width(message, scale);
    float th = 8.0f * scale;
    double gap = (double)th * 0.5 + 4.0 * (double)ui_scale;
    double ox = 0.0;
    double oy = -gap;
    if (span >= 1.0) {
        ox = dy / span * gap;
        oy = -dx / span * gap;
    }
    float tx = (float)((sx0 + sx1) * 0.5 + ox) - tw * 0.5f;
    float ty = (float)((sy0 + sy1) * 0.5 + oy) - th * 0.5f;
    if (tx < viewport.x || ty < viewport.y || tx + tw > viewport.x + viewport.w ||
        ty + th > viewport.y + viewport.h) {
        tx = (float)((sx0 + sx1) * 0.5 - ox) - tw * 0.5f;
        ty = (float)((sy0 + sy1) * 0.5 - oy) - th * 0.5f;
    }
    ucad_frame_text(frame, tx, ty, scale, hex(0xFFFFFF), message);
}

static void length_angle_label(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                               const UcadDrawing *drawing, double x0, double y0, double x1, double y1, int angle_only,
                               float ui_scale)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double dist = hypot(dx, dy);
    double deg = dist > 1e-12 ? atan2(dy, dx) * (180.0 / 3.141592653589793) : 0.0;
    char message[160];
    if (angle_only) {
        ucad_format_angle(drawing, deg, message, sizeof message);
    } else {
        char len[64];
        char ang[64];
        ucad_format_length(drawing, dist, len, sizeof len);
        ucad_format_angle(drawing, deg, ang, sizeof ang);
        snprintf(message, sizeof message, "%s  %s", len, ang);
    }
    draw_band_label(frame, view, viewport, x0, y0, x1, y1, message, ui_scale);
}

static void length_label(UcadFrame *frame, const UcadView *view, UcadViewport viewport, const UcadDrawing *drawing,
                         double x0, double y0, double x1, double y1, float ui_scale)
{
    char message[64];
    ucad_format_length(drawing, hypot(x1 - x0, y1 - y0), message, sizeof message);
    draw_band_label(frame, view, viewport, x0, y0, x1, y1, message, ui_scale);
}

static void draw_label_box(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                           const UcadDrawing *drawing, int index)
{
    double ax = 0.0;
    double ay = 0.0;
    double angle = 0.0;
    double width = 0.0;
    double height = 0.0;
    if (!ucad_line_label_geom(drawing, index, &ax, &ay, &angle, &width, &height)) {
        return;
    }
    double c = cos(angle);
    double s = sin(angle);
    double hx = width * 0.5;
    double hy = height * 0.5;
    double lx[4] = {-hx, hx, hx, -hx};
    double ly[4] = {-hy, -hy, hy, hy};
    double px[4];
    double py[4];
    for (int i = 0; i < 4; i++) {
        px[i] = ax + c * lx[i] - s * ly[i];
        py[i] = ay + s * lx[i] + c * ly[i];
    }
    UcadColor accent = hex(0x007ACC);
    for (int i = 0; i < 4; i++) {
        int next = (i + 1) % 4;
        world_segment(frame, view, viewport, px[i], py[i], px[next], py[next], accent);
    }
}

static float snap_min(float scale)
{
    float px = roundf(scale);
    return px < 1.0f ? 1.0f : px;
}

static void draw_icon(UcadFrame *frame, int index, float x, float y, float size, UcadColor color, UcadColor hole)
{
    float t = size > 16.0f ? 2.0f : 1.0f;
    if (index == 0) {
        fill(frame, x, y + size * 0.15f, size * 0.72f, size * 0.85f, color);
        fill(frame, x + t, y + size * 0.15f + t, size * 0.72f - 2.0f * t, size * 0.85f - 2.0f * t, hole);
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

static void draw_panel(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                       const UcadDrawing *drawing, float text_scale, float text_h);
static void draw_dropdowns(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale);
static void stroke_round_rect(UcadFrame *frame, float x, float y, float w, float h, float radius,
                              UcadColor color);
static void fill_dot(UcadFrame *frame, float cx, float cy, float radius, UcadColor color);
static void ui_line(UcadFrame *frame, float x0, float y0, float x1, float y1, UcadColor color);
static void draw_mark(UcadFrame *frame, float x, float y, float w, float h, float scale, UcadColor color);

static void draw_shell(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                       const UcadTuning *tune, const UcadView *view, const UcadDrawing *drawing,
                       double cursor_wx, double cursor_wy, int cursor_inside, double fps,
                       const char *backend)
{
    UcadColor tab_bar = hex(0x252526);
    UcadColor activity = tab_bar;
    UcadColor activity_on = hex(0x3C3C3C);
    UcadColor tab_on = hex(0x1E1E1E);
    UcadColor text_dim = hex(0x858585);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor white = hex(0xFFFFFF);
    UcadColor accent = hex(0x007ACC);
    UcadColor command_bg = tab_bar;
    float scale = layout->scale;
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    float radius = roundf(4.0f * scale);
    if (radius < 1.0f) {
        radius = 1.0f;
    }
    if (frame) {
        frame->chrome_line = frame->line_count;
        frame->chrome_tri = frame->tri_count;
    }

    fill(frame, layout->activity.x, layout->activity.y, layout->activity.w, layout->activity.h, activity);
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
            fill(frame, layout->activity.x + 3.0f, slot_y, snap_min(scale), stride, white);
        }
        float ix = layout->activity.x + (stride - icon) * 0.5f;
        float iy = slot_y + (stride - icon) * 0.5f;
        draw_icon(frame, i, ix, iy, icon, shell->activity == i ? white : text_dim,
                  shell->activity == i ? activity_on : activity);
    }

    fill(frame, layout->tabs.x, layout->tabs.y, layout->tabs.w, layout->tabs.h, tab_bar);
    int tab_count = shell->docs && shell->docs->count > 0 ? shell->docs->count : 1;
    int show_index = shell->docs && shell->docs->count > 0;
    for (int tab = 0; tab < tab_count; tab++) {
        float tx = 0.0f;
        float ty = 0.0f;
        float tw = 0.0f;
        float th = 0.0f;
        if (!ucad_tab_rect(shell, layout, tab, &tx, &ty, &tw, &th)) {
            continue;
        }
        const UcadDrawing *tab_drawing = drawing;
        int active = 1;
        if (show_index) {
            tab_drawing = &shell->docs->items[tab].drawing;
            active = tab == shell->docs->active;
        }
        if (active) {
            fill(frame, tx, ty, tw, th, tab_on);
        }
        char title[300];
        char base[256];
        if (tab_drawing && tab_drawing->name[0]) {
            snprintf(base, sizeof base, "%s", tab_drawing->name);
        } else {
            int number = tab_drawing && tab_drawing->untitled > 0 ? tab_drawing->untitled : 1;
            snprintf(base, sizeof base, "Drawing %d", number);
        }
        if (show_index && tab_drawing && tab_drawing->modified) {
            snprintf(title, sizeof title, "%d %s *", tab, base);
        } else if (show_index) {
            snprintf(title, sizeof title, "%d %s", tab, base);
        } else if (tab_drawing && tab_drawing->modified) {
            snprintf(title, sizeof title, "%s *", base);
        } else {
            snprintf(title, sizeof title, "%s", base);
        }
        float clip_r = tx + tw - 1.0f;
        float cx = 0.0f;
        float cy = 0.0f;
        float cw = 0.0f;
        float ch = 0.0f;
        int have_close = ucad_tab_close_rect(shell, layout, tab, &cx, &cy, &cw, &ch);
        if (have_close) {
            clip_r = cx - 2.0f * scale;
            if (clip_r < tx) {
                clip_r = tx;
            }
        }
        if (th > text_h) {
            text_box(frame, tx + 12.0f * scale, ty + (th - text_h) * 0.5f, text_scale,
                     active ? text_fg : text_dim, title, tx, ty, clip_r, ty + th);
        }
        if (have_close) {
            draw_mark(frame, cx, cy, cw, ch, scale, active ? text_fg : text_dim);
        }
    }

    if (layout->command.h > 0.0f) {
        fill(frame, layout->command.x, layout->command.y, layout->command.w, layout->command.h, command_bg);
        float accent_x = radius;
        if (accent_x * 2.0f > layout->command.w) {
            accent_x = layout->command.w * 0.5f;
        }
        fill(frame, layout->command.x + accent_x, layout->command.y + 2.0f, layout->command.w - 2.0f * accent_x,
             snap_min(scale), accent);
        float ty = layout->command.y + (layout->command.h - text_h) * 0.5f;
        float box_l = layout->command.x + 4.0f * scale;
        float box_r = layout->command.x + layout->command.w - 6.0f * scale;
        float box_t = layout->command.y;
        float box_b = layout->command.y + layout->command.h;
        float tx = layout->command.x + 10.0f * scale;
        float prompt = ucad_text_width(":", text_scale);
        int caret = shell->caret;
        if (caret < 0) {
            caret = 0;
        }
        if (caret > shell->command_len) {
            caret = shell->command_len;
        }
        char shown[sizeof shell->command];
        memcpy(shown, shell->command, sizeof shown);
        shown[caret] = 0;
        float caret_x = tx + prompt + 6.0f * scale + ucad_text_width(shown, text_scale);
        char ghost[160];
        ucad_shell_completion(shell, view, tune, scale, drawing, ghost, sizeof ghost);
        float ghost_w = ghost[0] ? ucad_text_width(ghost, text_scale) : 0.0f;
        float end = caret_x + ghost_w + snap_min(scale);
        if (end > box_r) {
            float shift = end - box_r;
            tx -= shift;
            caret_x -= shift;
        }
        text_box(frame, tx, ty, text_scale, text_fg, ":", box_l, box_t, box_r, box_b);
        memcpy(shown, shell->command, sizeof shown);
        text_box(frame, tx + prompt + 6.0f * scale, ty, text_scale, white, shown, box_l, box_t, box_r, box_b);
        if (ghost[0]) {
            UcadColor ghost_color = hex(0x9CDCFF);
            ghost_color.a = 0.62f;
            text_box(frame, caret_x, ty, text_scale, ghost_color, ghost, box_l, box_t, box_r, box_b);
        }
        if (caret_x >= box_l && caret_x <= box_r) {
            fill(frame, caret_x, ty, snap_min(scale), text_h, accent);
        }
    }

    fill(frame, layout->status.x, layout->status.y, layout->status.w, layout->status.h, activity);
    float sy = layout->status.y + (layout->status.h - text_h) * 0.5f;
    text(frame, layout->status.x + 10.0f * scale, sy, text_scale, text_fg, shell->status);

    UcadOsnapIcon osnap_icon;
    if (ucad_osnap_icon(layout, view, shell, drawing, scale, cursor_inside, cursor_wx, cursor_wy, backend, fps,
                        &osnap_icon)) {
        if (osnap_icon.prefix[0]) {
            text(frame, osnap_icon.text_x, sy, osnap_icon.text_scale, text_fg, osnap_icon.prefix);
        }
        if (osnap_icon.suffix[0]) {
            text(frame, osnap_icon.suffix_x, sy, osnap_icon.text_scale, text_fg, osnap_icon.suffix);
        }
        if (osnap_icon.show_snap) {
            UcadColor yellow = hex(0xF0E040);
            ui_line(frame, osnap_icon.ax, osnap_icon.ay, osnap_icon.bx, osnap_icon.by, yellow);
            ui_line(frame, osnap_icon.bx, osnap_icon.by, osnap_icon.cx, osnap_icon.cy, yellow);
            ui_line(frame, osnap_icon.cx, osnap_icon.cy, osnap_icon.ax, osnap_icon.ay, yellow);
            if (osnap_icon.crossed) {
                UcadColor cross = hex(0xCCCCCC);
                ui_line(frame, osnap_icon.bx, osnap_icon.ay, osnap_icon.cx, osnap_icon.by, cross);
                ui_line(frame, osnap_icon.cx, osnap_icon.ay, osnap_icon.bx, osnap_icon.by, cross);
            }
        }
    }

    if (cursor_inside && !(drawing && ucad_drawing_model_count(drawing) > 0)) {
        double sx, syw;
        ucad_view_world_to_screen(view, layout->viewport, 10.0, 6.0, &sx, &syw);
        if (sx > layout->viewport.x && syw > layout->viewport.y &&
            sx < layout->viewport.x + layout->viewport.w - 40.0f * scale &&
            syw < layout->viewport.y + layout->viewport.h - text_h) {
            text(frame, (float)sx + 4.0f, (float)syw - text_h - 2.0f, text_scale, text_dim, "10,6");
        }
    }
    draw_panel(frame, layout, shell, drawing, text_scale, text_h);

    UcadColor outline = hex(0x4A4A4A);
    stroke_round_rect(frame, layout->activity.x, layout->activity.y, layout->activity.w, layout->activity.h, radius,
                      outline);
    stroke_round_rect(frame, layout->tabs.x, layout->tabs.y, layout->tabs.w, layout->tabs.h, radius, outline);
    stroke_round_rect(frame, layout->viewport.x, layout->viewport.y, layout->viewport.w, layout->viewport.h, radius,
                      outline);
    if (layout->command.h > 1.0f) {
        stroke_round_rect(frame, layout->command.x, layout->command.y, layout->command.w, layout->command.h, radius,
                          outline);
    }
    stroke_round_rect(frame, layout->status.x, layout->status.y, layout->status.w, layout->status.h, radius, outline);
    if (layout->panel.w > 1.0f) {
        stroke_round_rect(frame, layout->panel.x, layout->panel.y, layout->panel.w, layout->panel.h, radius, outline);
    }
    for (int tab = 0; tab < tab_count; tab++) {
        float tx = 0.0f;
        float ty = 0.0f;
        float tw = 0.0f;
        float th = 0.0f;
        if (!ucad_tab_rect(shell, layout, tab, &tx, &ty, &tw, &th)) {
            continue;
        }
        stroke_round_rect(frame, tx, ty, tw, th, radius, outline);
    }
    float dot_x = 0.0f;
    float dot_y = 0.0f;
    float dot_r = 0.0f;
    float dot_space = 0.0f;
    if (ucad_split_metrics(layout, &dot_x, &dot_y, &dot_r, &dot_space)) {
        UcadColor dots = hex(0x6A6A6A);
        fill_dot(frame, dot_x, dot_y - dot_space, dot_r, dots);
        fill_dot(frame, dot_x, dot_y, dot_r, dots);
        fill_dot(frame, dot_x, dot_y + dot_space, dot_r, dots);
    }
    draw_dropdowns(frame, layout, shell, drawing, scale);
}

typedef struct UiVert {
    float x;
    float y;
} UiVert;

static int ui_inside_edge(float x, float y, int edge)
{
    if (edge == 0) {
        return x >= g_ui_x0;
    }
    if (edge == 1) {
        return x <= g_ui_x1;
    }
    if (edge == 2) {
        return y >= g_ui_y0;
    }
    return y <= g_ui_y1;
}

static void ui_cross_edge(float ax, float ay, float bx, float by, int edge, float *x, float *y)
{
    float dx = bx - ax;
    float dy = by - ay;
    float limit = g_ui_x0;
    if (edge == 1) {
        limit = g_ui_x1;
    } else if (edge == 2) {
        limit = g_ui_y0;
    } else if (edge == 3) {
        limit = g_ui_y1;
    }
    float denom = edge < 2 ? dx : dy;
    float along = edge < 2 ? ax : ay;
    float t = denom != 0.0f ? (limit - along) / denom : 0.0f;
    if (t < 0.0f) {
        t = 0.0f;
    }
    if (t > 1.0f) {
        t = 1.0f;
    }
    if (edge < 2) {
        *x = limit;
        *y = ay + dy * t;
    } else {
        *y = limit;
        *x = ax + dx * t;
    }
}

static int ui_clip_edge(const UiVert *in, int n, UiVert *out, int edge)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        UiVert a = in[i];
        UiVert b = in[(i + 1) % n];
        int ain = ui_inside_edge(a.x, a.y, edge);
        int bin = ui_inside_edge(b.x, b.y, edge);
        if (ain && bin) {
            if (m < 12) {
                out[m++] = b;
            }
        } else if (ain && !bin) {
            if (m < 12) {
                ui_cross_edge(a.x, a.y, b.x, b.y, edge, &out[m].x, &out[m].y);
                m++;
            }
        } else if (!ain && bin) {
            if (m < 11) {
                ui_cross_edge(a.x, a.y, b.x, b.y, edge, &out[m].x, &out[m].y);
                m++;
                out[m++] = b;
            }
        }
    }
    return m;
}

static void fill_tri_raw(UcadFrame *frame, float x0, float y0, float x1, float y1, float x2, float y2,
                         UcadColor color)
{
    UcadTri tri;
    tri.x0 = x0;
    tri.y0 = y0;
    tri.x1 = x1;
    tri.y1 = y1;
    tri.x2 = x2;
    tri.y2 = y2;
    tri.color = color;
    ucad_frame_tri(frame, tri);
}

static void fill_tri(UcadFrame *frame, float x0, float y0, float x1, float y1, float x2, float y2, UcadColor color)
{
    if (!g_ui_clip) {
        fill_tri_raw(frame, x0, y0, x1, y1, x2, y2, color);
        return;
    }
    if (ui_point_in(x0, y0) && ui_point_in(x1, y1) && ui_point_in(x2, y2)) {
        fill_tri_raw(frame, x0, y0, x1, y1, x2, y2, color);
        return;
    }
    float min_x = x0;
    float max_x = x0;
    float min_y = y0;
    float max_y = y0;
    float xs[3] = {x0, x1, x2};
    float ys[3] = {y0, y1, y2};
    for (int i = 1; i < 3; i++) {
        if (xs[i] < min_x) {
            min_x = xs[i];
        }
        if (xs[i] > max_x) {
            max_x = xs[i];
        }
        if (ys[i] < min_y) {
            min_y = ys[i];
        }
        if (ys[i] > max_y) {
            max_y = ys[i];
        }
    }
    if (max_x < g_ui_x0 || min_x > g_ui_x1 || max_y < g_ui_y0 || min_y > g_ui_y1) {
        return;
    }
    UiVert poly[12];
    UiVert next[12];
    poly[0].x = x0;
    poly[0].y = y0;
    poly[1].x = x1;
    poly[1].y = y1;
    poly[2].x = x2;
    poly[2].y = y2;
    int n = 3;
    for (int edge = 0; edge < 4; edge++) {
        n = ui_clip_edge(poly, n, next, edge);
        if (n < 3) {
            return;
        }
        memcpy(poly, next, (size_t)n * sizeof(UiVert));
    }
    for (int i = 1; i + 1 < n; i++) {
        fill_tri_raw(frame, poly[0].x, poly[0].y, poly[i].x, poly[i].y, poly[i + 1].x, poly[i + 1].y, color);
    }
}

static void ui_line(UcadFrame *frame, float x0, float y0, float x1, float y1, UcadColor color)
{
    if (g_ui_clip && !ucad_clip_line(&x0, &y0, &x1, &y1, g_ui_x0, g_ui_y0, g_ui_x1, g_ui_y1)) {
        return;
    }
    if (x0 == x1 && y0 == y1) {
        return;
    }
    UcadLine line;
    line.x0 = x0;
    line.y0 = y0;
    line.x1 = x1;
    line.y1 = y1;
    line.color = color;
    ucad_frame_line(frame, line);
}

/* Screen Y grows downward, so the math angle uses cy - sin. */
static void stroke_arc(UcadFrame *frame, float cx, float cy, float radius, float a0, float a1, UcadColor color)
{
    const int segs = 6;
    float px = cx + cosf(a0) * radius;
    float py = cy - sinf(a0) * radius;
    for (int i = 1; i <= segs; i++) {
        float t = (float)i / (float)segs;
        float angle = a0 + (a1 - a0) * t;
        float qx = cx + cosf(angle) * radius;
        float qy = cy - sinf(angle) * radius;
        ui_line(frame, px, py, qx, qy, color);
        px = qx;
        py = qy;
    }
}

static void stroke_round_rect(UcadFrame *frame, float x, float y, float w, float h, float radius, UcadColor color)
{
    if (w <= 2.0f || h <= 2.0f) {
        return;
    }
    float x0 = x + 0.5f;
    float y0 = y + 0.5f;
    float x1 = x + w - 0.5f;
    float y1 = y + h - 0.5f;
    float span = (x1 - x0) < (y1 - y0) ? (x1 - x0) : (y1 - y0);
    float r = radius;
    if (r > span * 0.5f) {
        r = span * 0.5f;
    }
    if (r < 0.5f) {
        ui_line(frame, x0, y0, x1, y0, color);
        ui_line(frame, x1, y0, x1, y1, color);
        ui_line(frame, x1, y1, x0, y1, color);
        ui_line(frame, x0, y1, x0, y0, color);
        return;
    }
    const float pi = 3.14159265f;
    stroke_arc(frame, x0 + r, y0 + r, r, pi, pi * 0.5f, color);
    ui_line(frame, x0 + r, y0, x1 - r, y0, color);
    stroke_arc(frame, x1 - r, y0 + r, r, pi * 0.5f, 0.0f, color);
    ui_line(frame, x1, y0 + r, x1, y1 - r, color);
    stroke_arc(frame, x1 - r, y1 - r, r, 0.0f, -pi * 0.5f, color);
    ui_line(frame, x1 - r, y1, x0 + r, y1, color);
    stroke_arc(frame, x0 + r, y1 - r, r, -pi * 0.5f, -pi, color);
    ui_line(frame, x0, y1 - r, x0, y0 + r, color);
}

static void fill_dot(UcadFrame *frame, float cx, float cy, float radius, UcadColor color)
{
    const int segs = 8;
    for (int i = 0; i < segs; i++) {
        float a0 = (float)i * (6.28318530718f / (float)segs);
        float a1 = (float)(i + 1) * (6.28318530718f / (float)segs);
        fill_tri(frame, cx, cy, cx + cosf(a0) * radius, cy - sinf(a0) * radius, cx + cosf(a1) * radius,
                 cy - sinf(a1) * radius, color);
    }
}

/* Joined chevron in a 16px box. The arms share the tip.
   down == 0 points right. down != 0 turns that stroke 90 degrees clockwise. */
static void draw_twistie(UcadFrame *frame, float x, float y, float size, UcadColor color, int down)
{
    float s = size / 16.0f;
    static const float px[6] = {5.7f, 11.278724f, 9.893617f, 5.0f, 5.7f, 5.0f};
    static const float py[6] = {2.3f, 8.0f, 8.0f, 3.0f, 13.7f, 13.0f};
    float qx[6];
    float qy[6];
    for (int i = 0; i < 6; i++) {
        float lx = px[i];
        float ly = py[i];
        if (down) {
            float dx = lx - 8.0f;
            float dy = ly - 8.0f;
            lx = 8.0f - dy;
            ly = 8.0f + dx;
        }
        qx[i] = x + lx * s;
        qy[i] = y + ly * s;
    }
    fill_tri(frame, qx[0], qy[0], qx[1], qy[1], qx[2], qy[2], color);
    fill_tri(frame, qx[0], qy[0], qx[2], qy[2], qx[3], qy[3], color);
    fill_tri(frame, qx[4], qy[4], qx[1], qy[1], qx[2], qy[2], color);
    fill_tri(frame, qx[4], qy[4], qx[2], qy[2], qx[5], qy[5], color);
}

static void fill_round_rect(UcadFrame *frame, float x, float y, float w, float h, float radius, UcadColor color)
{
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    float span = w < h ? w : h;
    float r = radius;
    if (r > span * 0.5f) {
        r = span * 0.5f;
    }
    if (r < 0.5f) {
        fill(frame, x, y, w, h, color);
        return;
    }
    fill(frame, x + r, y, w - 2.0f * r, h, color);
    fill(frame, x, y + r, r, h - 2.0f * r, color);
    fill(frame, x + w - r, y + r, r, h - 2.0f * r, color);
    const int segs = 6;
    const float pi = 3.14159265f;
    float step = (pi * 0.5f) / (float)segs;
    float corners[4][3] = {{x + r, y + r, pi},
                           {x + w - r, y + r, pi * 0.5f},
                           {x + w - r, y + h - r, 0.0f},
                           {x + r, y + h - r, -pi * 0.5f}};
    for (int c = 0; c < 4; c++) {
        float cx = corners[c][0];
        float cy = corners[c][1];
        float a0 = corners[c][2];
        for (int i = 0; i < segs; i++) {
            float t0 = a0 + (float)i * step;
            float t1 = a0 + (float)(i + 1) * step;
            fill_tri(frame, cx, cy, cx + cosf(t0) * r, cy - sinf(t0) * r, cx + cosf(t1) * r, cy - sinf(t1) * r,
                     color);
        }
    }
}

static void text_box_bold(UcadFrame *frame, float x, float y, float scale, UcadColor color, const char *message,
                          float x0, float y0, float x1, float y1)
{
    text_box(frame, x, y, scale, color, message, x0, y0, x1, y1);
    float offset = 0.5f * scale;
    if (offset < 0.6f) {
        offset = 0.6f;
    }
    text_box(frame, x + offset, y, scale, color, message, x0, y0, x1, y1);
}

static void draw_mark(UcadFrame *frame, float x, float y, float w, float h, float scale, UcadColor color)
{
    float text_h = 8.0f * (2.0f * scale < 1.0f ? 1.0f : 2.0f * scale);
    float tw = ucad_text_width("x", text_h / 8.0f);
    text_box(frame, x + (w - tw) * 0.5f, y + (h - text_h) * 0.5f, text_h / 8.0f, color, "x", x, y, x + w,
             y + h);
}

static void draw_plus(UcadFrame *frame, float x, float y, float w, float h, float scale, UcadColor color)
{
    float t = scale;
    if (t < 1.0f) {
        t = 1.0f;
    }
    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float arm = w * 0.28f;
    if (arm < 2.0f) {
        arm = 2.0f;
    }
    fill(frame, cx - arm, cy - t * 0.5f, arm * 2.0f, t, color);
    fill(frame, cx - t * 0.5f, cy - arm, t, arm * 2.0f, color);
}

static void draw_minus(UcadFrame *frame, float x, float y, float w, float h, float scale, UcadColor color)
{
    float t = scale;
    if (t < 1.0f) {
        t = 1.0f;
    }
    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float arm = w * 0.28f;
    if (arm < 2.0f) {
        arm = 2.0f;
    }
    fill(frame, cx - arm, cy - t * 0.5f, arm * 2.0f, t, color);
}

static void draw_bulb(UcadFrame *frame, float x, float y, float w, float h, int on, UcadColor color)
{
    float cx = x + w * 0.5f;
    float radius = w * 0.28f;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    float cy = y + h * 0.40f;
    float neck_w = radius * 0.9f;
    float neck_h = radius * 0.55f;
    float neck_x = cx - neck_w * 0.5f;
    float neck_y = cy + radius * 0.75f;
    if (on) {
        fill_dot(frame, cx, cy, radius, color);
        fill(frame, neck_x, neck_y, neck_w, neck_h, color);
        return;
    }
    const int segs = 10;
    float px = cx + radius;
    float py = cy;
    for (int i = 1; i <= segs; i++) {
        float angle = (float)i * (6.28318530718f / (float)segs);
        float qx = cx + cosf(angle) * radius;
        float qy = cy - sinf(angle) * radius;
        ui_line(frame, px, py, qx, qy, color);
        px = qx;
        py = qy;
    }
    ui_line(frame, neck_x, neck_y, neck_x + neck_w, neck_y, color);
    ui_line(frame, neck_x + neck_w, neck_y, neck_x + neck_w, neck_y + neck_h, color);
    ui_line(frame, neck_x + neck_w, neck_y + neck_h, neck_x, neck_y + neck_h, color);
    ui_line(frame, neck_x, neck_y + neck_h, neck_x, neck_y, color);
}

static void draw_active_x(UcadFrame *frame, float x, float y, float w, float h, UcadColor color)
{
    float inset = w * 0.28f;
    float x0 = x + inset;
    float x1 = x + w - inset;
    float span = x1 - x0;
    float y0 = y + (h - span) * 0.5f;
    float y1 = y0 + span;
    ui_line(frame, x0, y0, x1, y1, color);
    ui_line(frame, x0, y1, x1, y0, color);
}

static void draw_layer_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                            const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!shell || !drawing) {
        return;
    }
    UcadLayerBoxes boxes;
    ucad_layer_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor selected = hex(0x3C3C3C);
    UcadColor icon = hex(0x6A6A6A);
    UcadColor bulb = hex(0x9A9A9A);
    UcadColor accent = hex(0x007ACC);
    float title_y = card->y + boxes.pad;
    if (title_y + boxes.text_h > view_top && title_y < view_bot) {
        float right = card->x + card->w - card->close_w;
        text_box_bold(frame, card->x + boxes.pad, title_y, boxes.text_scale, title_color, "Layers", card->x + 2.0f,
                      view_top, right, view_bot);
        if (boxes.add_x + boxes.add_w <= card->close_x) {
            draw_plus(frame, boxes.add_x, title_y, boxes.add_w, boxes.row_h, scale, icon);
        }
        if (boxes.remove_x + boxes.remove_w <= card->close_x) {
            draw_minus(frame, boxes.remove_x, title_y, boxes.remove_w, boxes.row_h, scale, icon);
        }
    }
    int count = drawing->layer_count;
    int current = drawing->current_layer;
    for (int i = 0; i < count; i++) {
        float ry = card->y + boxes.pad + (float)(i + 1) * boxes.row_h;
        if (ry + boxes.row_h <= view_top || ry >= view_bot) {
            continue;
        }
        float top = ry < view_top ? view_top : ry;
        float bot = ry + boxes.row_h > view_bot ? view_bot : ry + boxes.row_h;
        if (i == shell->layer_row && bot > top) {
            fill(frame, card->x + 1.0f, top, card->w - 2.0f, bot - top, selected);
        }
        if (!drawing->layers) {
            continue;
        }
        const UcadLayer *layer = &drawing->layers[i];
        if (i == current && ry + boxes.row_h > view_top && ry < view_bot) {
            draw_active_x(frame, boxes.active_x, ry, boxes.active_w, boxes.row_h, accent);
        }
        char shown[280];
        float text_x = boxes.name_x;
        if (shell->layer_edit && i == shell->layer_row) {
            snprintf(shown, sizeof shown, "%s", shell->layer_text);
            int caret = shell->layer_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->layer_len) {
                caret = shell->layer_len;
            }
            char prefix[256];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->layer_text, (size_t)n);
            prefix[n] = 0;
            float caret_x = ucad_text_width(prefix, boxes.text_scale);
            float shift = 0.0f;
            if (caret_x > boxes.name_w - 4.0f) {
                shift = caret_x - (boxes.name_w - 4.0f);
            }
            text_x -= shift;
            float caret_draw = text_x + caret_x;
            if (caret_draw >= boxes.name_x && caret_draw <= boxes.name_x + boxes.name_w) {
                ui_line(frame, caret_draw, ry + 1.0f, caret_draw, ry + boxes.text_h - 1.0f, name_color);
            }
        } else {
            ucad_layer_label(layer->name, shown, sizeof shown);
        }
        text_box(frame, text_x, ry, boxes.text_scale, name_color, shown, boxes.name_x, view_top,
                 boxes.name_x + boxes.name_w, view_bot);
        draw_bulb(frame, boxes.bulb_x, ry, boxes.bulb_w, boxes.row_h, !layer->off, bulb);
        float swatch_y = ry + (boxes.row_h - boxes.swatch_s) * 0.5f;
        int red = 255;
        int green = 255;
        int blue = 255;
        int aci = layer->color > 0 ? layer->color : 7;
        ucad_aci_rgb(aci, &red, &green, &blue);
        unsigned rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
        fill(frame, boxes.swatch_x, swatch_y, boxes.swatch_s, boxes.swatch_s, hex(rgb));
        char hex_text[16];
        snprintf(hex_text, sizeof hex_text, " #%02X%02X%02X", red, green, blue);
        float value_h = 8.0f * boxes.value_scale;
        float value_y = ry + boxes.text_h - value_h;
        text_box(frame, boxes.hex_x, value_y, boxes.value_scale, value_color, hex_text, boxes.hex_x, view_top,
                 boxes.hex_x + boxes.hex_w + 2.0f, view_bot);
        if (boxes.ltype_x < card->close_x) {
            char ltype_text[256];
            ucad_layer_ltype_text(drawing, i, ltype_text, sizeof ltype_text);
            float ltype_right = boxes.ltype_x + boxes.ltype_w;
            if (ltype_right > card->close_x) {
                ltype_right = card->close_x;
            }
            text_box(frame, boxes.ltype_x, value_y, boxes.value_scale, value_color, ltype_text, boxes.ltype_x,
                     view_top, ltype_right, view_bot);
        }
        if (boxes.weight_x < card->close_x) {
            char weight_text[64];
            ucad_lineweight_text(layer->lineweight, weight_text, sizeof weight_text);
            float weight_right = boxes.weight_x + boxes.weight_w;
            if (weight_right > card->close_x) {
                weight_right = card->close_x;
            }
            text_box(frame, boxes.weight_x, value_y, boxes.value_scale, value_color, weight_text, boxes.weight_x,
                     view_top, weight_right, view_bot);
        }
    }
}

static float dropdown_alpha(const UcadShell *shell)
{
    int opacity = shell ? shell->menu_opacity : 95;
    if (opacity < 0) {
        opacity = 0;
    }
    if (opacity > 100) {
        opacity = 100;
    }
    return (float)opacity / 100.0f;
}

static void draw_palette(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                         const UcadDrawing *drawing, float scale)
{
    if (!geom || !geom->palette) {
        return;
    }
    float radius = roundf(4.0f * scale);
    if (radius < 1.0f) {
        radius = 1.0f;
    }
    UcadColor paper = hex(0x1E1E1E);
    UcadColor header = hex(0x333333);
    paper.a = dropdown_alpha(shell);
    header.a = paper.a;
    UcadColor outline = hex(0x4A4A4A);
    UcadColor title = hex(0x9CDCFF);
    UcadColor mark = hex(0x454545);
    UcadColor accent = hex(0x007ACC);
    fill(frame, geom->pal_x, geom->pal_y, geom->pal_w, geom->pal_h, paper);
    fill(frame, geom->pal_x, geom->pal_y, geom->pal_w, geom->pal_header, header);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    const char *heading = "Color";
    if (geom->pal_kind == 2) {
        heading = "Linetype";
    } else if (geom->pal_kind == 3) {
        heading = "Lineweight";
    }
    text_box_bold(frame, geom->pal_x + 8.0f * scale, geom->pal_y + (geom->pal_header - text_h) * 0.5f, text_scale,
                  title, heading, geom->pal_x, geom->pal_y, geom->pal_x + geom->pal_w - geom->pal_header,
                  geom->pal_y + geom->pal_header);
    draw_mark(frame, geom->pal_x + geom->pal_w - geom->pal_header, geom->pal_y, geom->pal_header, geom->pal_header,
              scale, mark);
    int current = 7;
    int picked = -1;
    if (shell && shell->palette_on == 4) {
        picked = ucad_line_choice_selected(drawing, UCAD_LINE_MENU_COLOR);
        current = picked >= 2 && picked <= 256 ? picked - 1 : 0;
    } else if (shell && shell->palette_on == 5) {
        picked = ucad_hatch_choice_selected(drawing, UCAD_HATCH_MENU_COLOR);
        current = picked >= 1 && picked <= 255 ? picked : 0;
    } else if (drawing && shell && shell->palette_layer >= 0 && shell->palette_layer < drawing->layer_count &&
               drawing->layers) {
        current = drawing->layers[shell->palette_layer].color;
    }
    if (geom->pal_kind == 2 || geom->pal_kind == 3) {
        int layer = shell ? shell->palette_layer : -1;
        int selected = geom->pal_kind == 2 ? ucad_ltype_choice_selected(drawing, layer)
                                           : ucad_lineweight_choice_selected(drawing, layer);
        UcadColor item = hex(0xCCCCCC);
        for (int row = 0; row < geom->pal_rows; row++) {
            float y = geom->pal_grid_y + (float)row * geom->pal_cell;
            char label[256];
            if (geom->pal_kind == 2) {
                ucad_ltype_choice_text(drawing, row, label, sizeof label);
            } else {
                ucad_lineweight_choice_text(drawing, layer, row, label, sizeof label);
            }
            text_box(frame, geom->pal_grid_x, y + 2.0f * scale, text_scale, item, label, geom->pal_grid_x, y,
                     geom->pal_x + geom->pal_w - 8.0f * scale, y + geom->pal_cell);
            if (row == selected) {
                float x0 = geom->pal_x + 4.0f * scale;
                float x1 = geom->pal_x + geom->pal_w - 4.0f * scale;
                float y0 = y + 1.0f;
                float y1 = y + geom->pal_cell - 1.0f;
                ui_line(frame, x0, y0, x1, y0, accent);
                ui_line(frame, x1, y0, x1, y1, accent);
                ui_line(frame, x1, y1, x0, y1, accent);
                ui_line(frame, x0, y1, x0, y0, accent);
            }
        }
        stroke_round_rect(frame, geom->pal_x, geom->pal_y, geom->pal_w, geom->pal_h, radius, outline);
        return;
    }
    if (geom->pal_extra > 0 && geom->pal_extra_h > 0.0f) {
        UcadColor item = hex(0xCCCCCC);
        float top = geom->pal_grid_y - (float)geom->pal_extra * geom->pal_extra_h;
        for (int row = 0; row < geom->pal_extra; row++) {
            const char *label = "";
            if (shell && shell->palette_on == 4) {
                label = row == 0 ? "ByLayer" : "ByBlock";
            } else if (shell && shell->palette_on == 5) {
                label = "None";
            }
            float y = top + (float)row * geom->pal_extra_h;
            text_box(frame, geom->pal_grid_x, y + 2.0f * scale, text_scale, item, label, geom->pal_grid_x, y,
                     geom->pal_x + geom->pal_w - 8.0f * scale, y + geom->pal_extra_h);
            if (row == picked) {
                float x0 = geom->pal_x + 4.0f * scale;
                float x1 = geom->pal_x + geom->pal_w - 4.0f * scale;
                float y0 = y + 1.0f;
                float y1 = y + geom->pal_extra_h - 1.0f;
                ui_line(frame, x0, y0, x1, y0, accent);
                ui_line(frame, x1, y0, x1, y1, accent);
                ui_line(frame, x1, y1, x0, y1, accent);
                ui_line(frame, x0, y1, x0, y0, accent);
            }
        }
    }
    for (int aci = 1; aci <= 255; aci++) {
        float x = 0.0f;
        float y = 0.0f;
        float s = 0.0f;
        if (!ucad_palette_cell(geom, aci, &x, &y, &s)) {
            continue;
        }
        int red = 255;
        int green = 255;
        int blue = 255;
        ucad_aci_rgb(aci, &red, &green, &blue);
        unsigned rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
        fill(frame, x, y, s, s, hex(rgb));
        if (aci == current) {
            ui_line(frame, x, y, x + s, y, accent);
            ui_line(frame, x + s, y, x + s, y + s, accent);
            ui_line(frame, x + s, y + s, x, y + s, accent);
            ui_line(frame, x, y + s, x, y, accent);
        }
    }
    stroke_round_rect(frame, geom->pal_x, geom->pal_y, geom->pal_w, geom->pal_h, radius, outline);
}

static const char *units_row_label(int kind)
{
    if (kind == UCAD_UNITS_LENGTH) {
        return "Length";
    }
    if (kind == UCAD_UNITS_ANGLE) {
        return "Angle";
    }
    if (kind == UCAD_UNITS_INSERT) {
        return "Insertion scale";
    }
    if (kind == UCAD_UNITS_DIR) {
        return "Direction";
    }
    if (kind == UCAD_UNITS_LIGHT) {
        return "Lighting";
    }
    if (kind == UCAD_UNITS_LTYPE || kind == UCAD_UNITS_ATYPE) {
        return "Type";
    }
    if (kind == UCAD_UNITS_LPREC || kind == UCAD_UNITS_APREC) {
        return "Precision";
    }
    if (kind == UCAD_UNITS_INSUNITS || kind == UCAD_UNITS_LIGHTING) {
        return "Units";
    }
    if (kind == UCAD_UNITS_BASE) {
        return "Base Angle";
    }
    if (kind == UCAD_UNITS_CUSTOM) {
        return "Custom Angle";
    }
    return "";
}

static void draw_units_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                            const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_units_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_units_row_count(shell->units_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_units_row_kind(shell->units_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Drawing Units",
                          card->x + 2.0f, view_top, right, view_bot);
            continue;
        }
        int section = kind >= UCAD_UNITS_LENGTH && kind <= UCAD_UNITS_LIGHT;
        float text_x = card->x + boxes.pad;
        if (section) {
            int bit = kind == UCAD_UNITS_LENGTH   ? UCAD_UNITS_OPEN_LENGTH
                      : kind == UCAD_UNITS_ANGLE  ? UCAD_UNITS_OPEN_ANGLE
                      : kind == UCAD_UNITS_INSERT ? UCAD_UNITS_OPEN_INSERT
                      : kind == UCAD_UNITS_DIR    ? UCAD_UNITS_OPEN_DIR
                                                  : UCAD_UNITS_OPEN_LIGHT;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->units_open & bit) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, units_row_label(kind), card->x + 2.0f,
                     view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[32];
        snprintf(label, sizeof label, "%s: ", units_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        int custom = kind == UCAD_UNITS_CUSTOM;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        if (!custom) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        char value[64];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (custom && shell->units_edit) {
            snprintf(value, sizeof value, "%s", shell->units_text);
            int caret = shell->units_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->units_len) {
                caret = shell->units_len;
            }
            char prefix[32];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->units_text, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_units_value_text(drawing, kind, value, sizeof value);
        }
        float value_right = custom ? boxes.box_x + boxes.box_w - 4.0f * scale : arrow_x - 2.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, boxes.box_x + 4.0f * scale, value_y, boxes.value_scale, value_color, value,
                 boxes.box_x + 2.0f, view_top, value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_units_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                            const UcadDrawing *drawing, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->units_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int type = 2;
    if (shell->units_menu == UCAD_UNITS_MENU_LPREC && drawing) {
        type = drawing->lunits;
    } else if (shell->units_menu == UCAD_UNITS_MENU_APREC && drawing) {
        type = drawing->aunits;
    }
    int selected = ucad_units_choice_selected(drawing, shell->units_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[64];
        ucad_units_choice_text(shell->units_menu, type, choice, label, sizeof label);
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, geom->menu_x + 6.0f * scale, ty, text_scale, text_fg, label, geom->menu_x + 2.0f,
                 geom->menu_y, geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static const char *hatch_row_label(int kind)
{
    if (kind == UCAD_HATCH_APPEAR) {
        return "Appearance";
    }
    if (kind == UCAD_HATCH_BEHAVE) {
        return "Behavior";
    }
    if (kind == UCAD_HATCH_PATTERN) {
        return "Pattern";
    }
    if (kind == UCAD_HATCH_SCALE) {
        return "Scale";
    }
    if (kind == UCAD_HATCH_ANGLE) {
        return "Angle";
    }
    if (kind == UCAD_HATCH_COLOR) {
        return "Alt color";
    }
    if (kind == UCAD_HATCH_TRANS) {
        return "Transparency";
    }
    if (kind == UCAD_HATCH_ASSOC) {
        return "Associative";
    }
    if (kind == UCAD_HATCH_ISLAND) {
        return "Island detection";
    }
    if (kind == UCAD_HATCH_ORDER) {
        return "Draw order";
    }
    if (kind == UCAD_HATCH_GAP) {
        return "Gap tolerance";
    }
    return "";
}

static void draw_switch(UcadFrame *frame, const UcadSwitchGeom *sw)
{
    if (!frame || !sw || sw->w <= 0.0f || sw->h <= 0.0f) {
        return;
    }
    /* A radius of half the height collapses the rounded-rect corners onto two
       centers, and that fan leaves the upper-left and lower-right quarters empty.
       A center bar plus two circles closes both ends. */
    UcadColor track = hex(sw->track);
    float radius = sw->h * 0.5f;
    if (radius > sw->w * 0.5f) {
        radius = sw->w * 0.5f;
    }
    float cy = sw->y + sw->h * 0.5f;
    fill(frame, sw->x + radius, sw->y, sw->w - 2.0f * radius, sw->h, track);
    fill_dot(frame, sw->x + radius, cy, radius, track);
    fill_dot(frame, sw->x + sw->w - radius, cy, radius, track);
    fill_dot(frame, sw->knob_x, sw->knob_y, sw->knob_r, hex(sw->knob));
}

static void draw_slider(UcadFrame *frame, const UcadSliderGeom *slider)
{
    if (!frame || !slider || slider->w <= 0.0f || slider->h <= 0.0f) {
        return;
    }
    float radius = slider->h * 0.5f;
    if (radius > slider->w * 0.5f) {
        radius = slider->w * 0.5f;
    }
    float cy = slider->y + slider->h * 0.5f;
    float left = slider->x + radius;
    float right = slider->x + slider->w - radius;
    UcadColor off = hex(0x000000);
    UcadColor on = hex(0x3A3A3A);
    if (slider->w > 2.0f * radius) {
        fill(frame, left, slider->y, slider->w - 2.0f * radius, slider->h, off);
    }
    fill_dot(frame, left, cy, radius, off);
    fill_dot(frame, right, cy, radius, off);
    if (slider->knob_x > left + 0.25f) {
        fill_dot(frame, left, cy, radius, on);
        float bar_r = slider->knob_x < right ? slider->knob_x : right;
        if (bar_r > left) {
            fill(frame, left, slider->y, bar_r - left, slider->h, on);
        }
    }
    if (slider->knob_x >= right - 0.25f) {
        fill_dot(frame, right, cy, radius, on);
    }
    fill_dot(frame, slider->knob_x, slider->knob_y, slider->knob_r, hex(0xFFFFFF));
}

static void draw_hatch_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                            const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_hatch_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_hatch_row_count(shell->hatch_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_hatch_row_kind(shell->hatch_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Hatch/Fill", card->x + 2.0f,
                          view_top, right, view_bot);
            continue;
        }
        int section = kind == UCAD_HATCH_APPEAR || kind == UCAD_HATCH_BEHAVE;
        float text_x = card->x + boxes.pad;
        if (section) {
            int bit = kind == UCAD_HATCH_APPEAR ? UCAD_HATCH_OPEN_APPEAR : UCAD_HATCH_OPEN_BEHAVE;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->hatch_open & bit) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, hatch_row_label(kind), card->x + 2.0f, view_top,
                     right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[40];
        snprintf(label, sizeof label, "%s: ", hatch_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int switched = kind == UCAD_HATCH_ASSOC || kind == UCAD_HATCH_ISLAND;
        int dropdown = kind == UCAD_HATCH_PATTERN || kind == UCAD_HATCH_COLOR || kind == UCAD_HATCH_ORDER;
        int editing = shell->hatch_edit == kind;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        if (switched) {
            int on = 0;
            if (drawing) {
                on = kind == UCAD_HATCH_ASSOC ? drawing->hatch_assoc : drawing->hatch_island;
            }
            UcadSwitchGeom sw;
            ucad_switch_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, scale, on, &sw);
            draw_switch(frame, &sw);
            continue;
        }
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        if (dropdown) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        char value[96];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (editing) {
            snprintf(value, sizeof value, "%s", shell->hatch_text);
            int caret = shell->hatch_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->hatch_len) {
                caret = shell->hatch_len;
            }
            char prefix[32];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->hatch_text, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_hatch_value_text(drawing, kind, value, sizeof value);
        }
        float text_left = boxes.box_x + 4.0f * scale;
        if (!editing && kind == UCAD_HATCH_COLOR && drawing && drawing->hatch_bg >= 1 && drawing->hatch_bg <= 255) {
            int red = 255;
            int green = 255;
            int blue = 255;
            ucad_aci_rgb(drawing->hatch_bg, &red, &green, &blue);
            unsigned rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
            float swatch = boxes.value_h;
            float sy = box_y + (boxes.box_h - swatch) * 0.5f;
            fill(frame, text_left, sy, swatch, swatch, hex(rgb));
            text_left += swatch + 3.0f * scale;
        }
        float value_right = dropdown ? arrow_x - 2.0f * scale : boxes.box_x + boxes.box_w - 4.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, text_left, value_y, boxes.value_scale, value_color, value, boxes.box_x + 2.0f, view_top,
                 value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_hatch_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                            const UcadDrawing *drawing, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->hatch_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int selected = ucad_hatch_choice_selected(drawing, shell->hatch_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[96];
        ucad_hatch_choice_text(shell->hatch_menu, choice, label, sizeof label);
        float tx = geom->menu_x + 6.0f * scale;
        if (shell->hatch_menu == UCAD_HATCH_MENU_COLOR && choice >= 1 && choice <= 255) {
            int red = 255;
            int green = 255;
            int blue = 255;
            ucad_aci_rgb(choice, &red, &green, &blue);
            unsigned rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
            float swatch = text_h;
            float sy = ry + (geom->menu_row_h - swatch) * 0.5f;
            fill(frame, tx, sy, swatch, swatch, hex(rgb));
            tx += swatch + 4.0f * scale;
        }
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, tx, ty, text_scale, text_fg, label, geom->menu_x + 2.0f, geom->menu_y,
                 geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static void draw_line_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_line_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_line_row_count(shell->line_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_line_row_kind(shell->line_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Line", card->x + 2.0f,
                          view_top, right, view_bot);
            continue;
        }
        int section = kind == UCAD_LINE_APPEAR || kind == UCAD_LINE_SCALE;
        float text_x = card->x + boxes.pad;
        if (section) {
            int bit = kind == UCAD_LINE_APPEAR ? UCAD_LINE_OPEN_APPEAR : UCAD_LINE_OPEN_SCALE;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->line_open & bit) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, ucad_line_row_label(kind), card->x + 2.0f,
                     view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[48];
        snprintf(label, sizeof label, "%s: ", ucad_line_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int dropdown = kind == UCAD_LINE_COLOR || kind == UCAD_LINE_LTYPE || kind == UCAD_LINE_WEIGHT;
        int editing = shell->line_edit == kind;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        if (dropdown) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        char value[96];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (editing) {
            snprintf(value, sizeof value, "%s", shell->line_text);
            int caret = shell->line_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->line_len) {
                caret = shell->line_len;
            }
            char prefix[32];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->line_text, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_line_value_text(drawing, kind, value, sizeof value);
        }
        float text_left = boxes.box_x + 4.0f * scale;
        if (!editing && kind == UCAD_LINE_COLOR) {
            unsigned rgb = 0;
            if (ucad_line_swatch(drawing, &rgb)) {
                float swatch = boxes.value_h;
                float sy = box_y + (boxes.box_h - swatch) * 0.5f;
                fill(frame, text_left, sy, swatch, swatch, hex(rgb));
                text_left += swatch + 3.0f * scale;
            }
        }
        float value_right = dropdown ? arrow_x - 2.0f * scale : boxes.box_x + boxes.box_w - 4.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, text_left, value_y, boxes.value_scale, value_color, value, boxes.box_x + 2.0f, view_top,
                 value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_line_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->line_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int selected = ucad_line_choice_selected(drawing, shell->line_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[96];
        ucad_line_choice_text(drawing, shell->line_menu, choice, label, sizeof label);
        float tx = geom->menu_x + 6.0f * scale;
        if (shell->line_menu == UCAD_LINE_MENU_COLOR && choice >= 2 && choice <= 256) {
            int red = 255;
            int green = 255;
            int blue = 255;
            ucad_aci_rgb(choice - 1, &red, &green, &blue);
            unsigned rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
            float swatch = text_h;
            float sy = ry + (geom->menu_row_h - swatch) * 0.5f;
            fill(frame, tx, sy, swatch, swatch, hex(rgb));
            tx += swatch + 4.0f * scale;
        }
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, tx, ty, text_scale, text_fg, label, geom->menu_x + 2.0f, geom->menu_y,
                 geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static void draw_dim_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                          const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_dim_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_dim_row_count(shell->dims_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_dim_row_kind(shell->dims_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Dimensions", card->x + 2.0f,
                          view_top, right, view_bot);
            continue;
        }
        int section = kind == UCAD_DIM_APPEAR || kind == UCAD_DIM_LAYER;
        float text_x = card->x + boxes.pad;
        if (section) {
            int bit = kind == UCAD_DIM_APPEAR ? UCAD_DIM_OPEN_APPEAR : UCAD_DIM_OPEN_LAYER;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->dims_open & bit) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, ucad_dim_row_label(kind), card->x + 2.0f,
                     view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[48];
        snprintf(label, sizeof label, "%s: ", ucad_dim_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int dropdown = kind == UCAD_DIM_UNITS || kind == UCAD_DIM_DIMLAYER;
        int editing = shell->dims_edit == kind;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        if (dropdown) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        char value[96];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (editing) {
            snprintf(value, sizeof value, "%s", shell->dims_text);
            int caret = shell->dims_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->dims_len) {
                caret = shell->dims_len;
            }
            char prefix[32];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->dims_text, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_dim_value_text(drawing, kind, value, sizeof value);
        }
        float text_left = boxes.box_x + 4.0f * scale;
        float value_right = dropdown ? arrow_x - 2.0f * scale : boxes.box_x + boxes.box_w - 4.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, text_left, value_y, boxes.value_scale, value_color, value, boxes.box_x + 2.0f, view_top,
                 value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_file_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell, float scale,
                           float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_file_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_file_row_count(shell->file_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_file_row_kind(shell->file_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Open/Save", card->x + 2.0f,
                          view_top, right, view_bot);
            continue;
        }
        int section = kind == UCAD_FILE_PROJECT || kind == UCAD_FILE_FILE;
        float text_x = card->x + boxes.pad;
        if (section) {
            int open = kind == UCAD_FILE_FILE && (shell->file_open & UCAD_FILE_OPEN_FILE) != 0;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, open);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, kind == UCAD_FILE_PROJECT ? value_color : name_color,
                     ucad_file_row_label(kind), card->x + 2.0f, view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        if (kind == UCAD_FILE_FORMAT || kind == UCAD_FILE_TAGS) {
            text_x += boxes.indent;
        }
        if (kind == UCAD_FILE_OPEN_BROWSE || kind == UCAD_FILE_SAVE_BROWSE) {
            float bx = 0.0f;
            float by = 0.0f;
            float bw = 0.0f;
            float bh = 0.0f;
            ucad_file_browse_rect(&boxes, ry, scale, &bx, &by, &bw, &bh);
            int pressed = shell->file_press == kind;
            if (pressed) {
                by += scale;
            }
            fill_round_rect(frame, bx, by, bw, bh, radius, hex(pressed ? 0x1A1A1A : 0x333333));
            stroke_round_rect(frame, bx, by, bw, bh, radius, outline);
            float caption_w = ucad_text_width("Browse", boxes.value_scale);
            float caption_x = bx + (bw - caption_w) * 0.5f;
            float caption_y = by + (bh - boxes.value_h) * 0.5f;
            text_box(frame, caption_x, caption_y, boxes.value_scale, name_color, "Browse", bx, by, bx + bw, by + bh);
            continue;
        }
        char label[32];
        snprintf(label, sizeof label, "%s: ", ucad_file_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int dropdown = kind == UCAD_FILE_FORMAT;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        if (dropdown) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        const char *edited = NULL;
        int edited_len = 0;
        int edited_caret = 0;
        if (shell->file_edit == kind && kind == UCAD_FILE_OPEN) {
            edited = shell->file_open_text;
            edited_len = shell->file_open_len;
            edited_caret = shell->file_open_caret;
        } else if (shell->file_edit == kind && kind == UCAD_FILE_SAVE) {
            edited = shell->file_save_text;
            edited_len = shell->file_save_len;
            edited_caret = shell->file_save_caret;
        } else if (shell->file_edit == kind && kind == UCAD_FILE_TAGS) {
            edited = shell->file_tags;
            edited_len = shell->file_tags_len;
            edited_caret = shell->file_tags_caret;
        }
        char value[512];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (edited) {
            snprintf(value, sizeof value, "%s", edited);
            int caret = edited_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > edited_len) {
                caret = edited_len;
            }
            char prefix[512];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, edited, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_file_value_text(shell, kind, value, sizeof value);
        }
        float text_left = boxes.box_x + 4.0f * scale;
        float value_right = dropdown ? arrow_x - 2.0f * scale : boxes.box_x + boxes.box_w - 4.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, text_left, value_y, boxes.value_scale, value_color, value, boxes.box_x + 2.0f, view_top,
                 value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_file_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->file_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int selected = ucad_file_choice_selected(shell, shell->file_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[64];
        ucad_file_choice_text(shell->file_menu, choice, label, sizeof label);
        float tx = geom->menu_x + 6.0f * scale;
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, tx, ty, text_scale, text_fg, label, geom->menu_x + 2.0f, geom->menu_y,
                 geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static void draw_dim_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                          const UcadDrawing *drawing, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->dims_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int selected = ucad_dim_choice_selected(drawing, shell->dims_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[96];
        ucad_dim_choice_text(drawing, shell->dims_menu, choice, label, sizeof label);
        float tx = geom->menu_x + 6.0f * scale;
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, tx, ty, text_scale, text_fg, label, geom->menu_x + 2.0f, geom->menu_y,
                 geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static const char *settings_row_label(int kind)
{
    if (kind == UCAD_SETTINGS_APPEAR) {
        return "Appearance";
    }
    if (kind == UCAD_SETTINGS_GRID) {
        return "Grid intensity";
    }
    if (kind == UCAD_SETTINGS_MENU) {
        return "Dropdown transparency";
    }
    return "";
}

static void draw_settings_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell, float scale,
                               float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_settings_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    int count = ucad_settings_row_count(shell->settings_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_settings_row_kind(shell->settings_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Global settings",
                          card->x + 2.0f, view_top, right, view_bot);
            continue;
        }
        float text_x = card->x + boxes.pad;
        if (kind == UCAD_SETTINGS_APPEAR) {
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->settings_open & UCAD_SETTINGS_OPEN_APPEAR) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, settings_row_label(kind), card->x + 2.0f,
                     view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[40];
        snprintf(label, sizeof label, "%s: ", settings_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int value = kind == UCAD_SETTINGS_GRID ? shell->grid_intensity : shell->menu_opacity;
        UcadSliderGeom slider;
        ucad_slider_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, scale, boxes.value_scale, value,
                         kind == UCAD_SETTINGS_MENU, &slider);
        draw_slider(frame, &slider);
        text_box(frame, slider.value_x, slider.value_y, boxes.value_scale, value_color, slider.text, boxes.box_x,
                 view_top, boxes.box_x + boxes.box_w + 1.0f, view_bot);
    }
}

static const char *osnap_row_label(int kind)
{
    switch (kind) {
    case UCAD_OSNAP_ROW_GRID:
        return "Grid snap";
    case UCAD_OSNAP_ROW_END:
        return "Endpoint";
    case UCAD_OSNAP_ROW_MID:
        return "Midpoint";
    case UCAD_OSNAP_ROW_CEN:
        return "Center";
    case UCAD_OSNAP_ROW_GCE:
        return "Geometric center";
    case UCAD_OSNAP_ROW_NOD:
        return "Node";
    case UCAD_OSNAP_ROW_QUA:
        return "Quadrant";
    case UCAD_OSNAP_ROW_INT:
        return "Intersection";
    case UCAD_OSNAP_ROW_PER:
        return "Perpendicular";
    case UCAD_OSNAP_ROW_TAN:
        return "Tangent";
    case UCAD_OSNAP_ROW_NEA:
        return "Nearest";
    case UCAD_OSNAP_ROW_PAR:
        return "Parallel";
    default:
        return "";
    }
}

static void draw_osnap_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell, float scale,
                            float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_osnap_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    int count = ucad_osnap_row_count();
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_osnap_row_kind(r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Object Snaps",
                          card->x + 2.0f, view_top, right, view_bot);
            continue;
        }
        char label[40];
        snprintf(label, sizeof label, "%s: ", osnap_row_label(kind));
        text_box(frame, card->x + boxes.pad, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top,
                 boxes.box_x, view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        UcadSwitchGeom sw;
        ucad_switch_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, scale, ucad_osnap_switch_on(shell, kind),
                         &sw);
        draw_switch(frame, &sw);
    }
}

static void draw_text_card(UcadFrame *frame, const UcadCardGeom *card, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale, float view_top, float view_bot)
{
    if (!frame || !card || !shell) {
        return;
    }
    UcadUnitsBoxes boxes;
    ucad_text_boxes(scale, card->x, &boxes);
    UcadColor title_color = hex(0x9CDCFF);
    UcadColor name_color = hex(0xCCCCCC);
    UcadColor value_color = hex(0x8A8A8A);
    UcadColor twistie = hex(0xC5C5C5);
    UcadColor outline = hex(0x6A6A6A);
    float radius = 3.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    int count = ucad_text_row_count(shell->text_open);
    for (int r = 0; r < count; r++) {
        float ry = card->y + boxes.pad + (float)r * boxes.row_h;
        if (ry + boxes.text_h <= view_top || ry >= view_bot) {
            continue;
        }
        float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - boxes.pad;
        int kind = ucad_text_row_kind(shell->text_open, r);
        if (r == 0) {
            text_box_bold(frame, card->x + boxes.pad, ry, boxes.text_scale, title_color, "Text", card->x + 2.0f,
                          view_top, right, view_bot);
            continue;
        }
        int section = kind == UCAD_TEXT_APPEAR || kind == UCAD_TEXT_MULTI;
        float text_x = card->x + boxes.pad;
        if (section) {
            int bit = kind == UCAD_TEXT_APPEAR ? UCAD_TEXT_OPEN_APPEAR : UCAD_TEXT_OPEN_MULTI;
            if (ry >= view_top && ry + boxes.text_h <= view_bot) {
                draw_twistie(frame, text_x, ry, boxes.text_h, twistie, (shell->text_open & bit) != 0);
            }
            text_x += boxes.indent;
            text_box(frame, text_x, ry, boxes.text_scale, name_color, ucad_text_row_label(kind), card->x + 2.0f,
                     view_top, right, view_bot);
            continue;
        }
        text_x += boxes.indent;
        char label[40];
        snprintf(label, sizeof label, "%s: ", ucad_text_row_label(kind));
        text_box(frame, text_x, ry, boxes.text_scale, name_color, label, card->x + 2.0f, view_top, boxes.box_x,
                 view_bot);
        float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
        if (box_y < ry) {
            box_y = ry;
        }
        int dropdown = kind == UCAD_TEXT_STYLE || kind == UCAD_TEXT_JUST;
        int editing = shell->text_edit == kind;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f * scale - boxes.arrow;
        stroke_round_rect(frame, boxes.box_x, box_y, boxes.box_w, boxes.box_h, radius, outline);
        if (dropdown) {
            float ay = box_y + (boxes.box_h - boxes.arrow) * 0.5f;
            draw_twistie(frame, arrow_x, ay, boxes.arrow, twistie, 1);
        }
        char value[96];
        value[0] = 0;
        float caret_x = 0.0f;
        int show_caret = 0;
        if (editing) {
            snprintf(value, sizeof value, "%s", shell->text_text);
            int caret = shell->text_caret;
            if (caret < 0) {
                caret = 0;
            }
            if (caret > shell->text_len) {
                caret = shell->text_len;
            }
            char prefix[32];
            int n = caret;
            if (n > (int)sizeof prefix - 1) {
                n = (int)sizeof prefix - 1;
            }
            memcpy(prefix, shell->text_text, (size_t)n);
            prefix[n] = 0;
            caret_x = boxes.box_x + 4.0f * scale + ucad_text_width(prefix, boxes.value_scale);
            show_caret = 1;
        } else {
            ucad_text_value_text(drawing, kind, value, sizeof value);
        }
        float text_left = boxes.box_x + 4.0f * scale;
        float value_right = dropdown ? arrow_x - 2.0f * scale : boxes.box_x + boxes.box_w - 4.0f * scale;
        float value_y = ry + boxes.text_h - boxes.value_h;
        text_box(frame, text_left, value_y, boxes.value_scale, value_color, value, boxes.box_x + 2.0f, view_top,
                 value_right, view_bot);
        if (show_caret && caret_x >= boxes.box_x && caret_x <= value_right) {
            ui_line(frame, caret_x, box_y + 2.0f * scale, caret_x, box_y + boxes.box_h - 2.0f * scale, name_color);
        }
    }
}

static void draw_text_menu(UcadFrame *frame, const UcadPanelGeom *geom, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale)
{
    if (!frame || !geom || !geom->units_menu || !shell || !shell->text_menu) {
        return;
    }
    float radius = 4.0f * scale;
    if (radius < 2.0f) {
        radius = 2.0f;
    }
    UcadColor veil = hex(0x1E1E1E);
    veil.a = dropdown_alpha(shell);
    UcadColor outline = hex(0x6A6A6A);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor accent = hex(0x007ACC);
    fill_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, veil);
    int selected = ucad_text_choice_selected(drawing, shell->text_menu);
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float text_h = 8.0f * text_scale;
    for (int i = 0; i < geom->menu_rows; i++) {
        int choice = geom->menu_first + i;
        float ry = geom->menu_list_y + (float)i * geom->menu_row_h;
        if (choice == selected) {
            float inset = 3.0f * scale;
            float x0 = geom->menu_x + inset;
            float y0 = ry + 1.0f * scale;
            float x1 = geom->menu_x + geom->menu_w - inset;
            float y1 = ry + geom->menu_row_h - 1.0f * scale;
            ui_line(frame, x0, y0, x1, y0, accent);
            ui_line(frame, x1, y0, x1, y1, accent);
            ui_line(frame, x1, y1, x0, y1, accent);
            ui_line(frame, x0, y1, x0, y0, accent);
        }
        char label[96];
        ucad_text_choice_text(drawing, shell->text_menu, choice, label, sizeof label);
        float tx = geom->menu_x + 6.0f * scale;
        float ty = ry + (geom->menu_row_h - text_h) * 0.5f;
        text_box(frame, tx, ty, text_scale, text_fg, label, geom->menu_x + 2.0f, geom->menu_y,
                 geom->menu_x + geom->menu_w - 4.0f * scale, geom->menu_y + geom->menu_h);
    }
    stroke_round_rect(frame, geom->menu_x, geom->menu_y, geom->menu_w, geom->menu_h, radius, outline);
}

static void draw_panel(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                       const UcadDrawing *drawing, float text_scale, float text_h)
{
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    if (!geom.open) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    UcadColor paper = hex(0x1E1E1E);
    UcadColor header = hex(0x252526);
    UcadColor major = hex(0x454545);
    UcadColor text_fg = hex(0xCCCCCC);
    UcadColor black = hex(0x000000);
    UcadColor thumb = hex(0x858585);
    fill(frame, geom.x, geom.y, geom.w, geom.h, paper);
    fill(frame, geom.x, geom.y, geom.w, geom.header, header);
    draw_mark(frame, geom.close_x, geom.close_y, geom.close_w, geom.close_h, scale, text_fg);
    float view_top = geom.body;
    float view_bot = geom.y + geom.h;
    float row_h = text_h + 4.0f * scale;
    float pad = 8.0f * scale;
    float arrow = text_h;
    UcadColor twistie = hex(0xC5C5C5);
    float clip_r = geom.x + geom.w - geom.gutter;
    if (clip_r < geom.x) {
        clip_r = geom.x;
    }
    /* Scrolled fields stop at the column body and before the scrollbar. */
    ui_clip_begin(geom.x, view_top, clip_r, view_bot);
    for (int i = 0; i < geom.ncard; i++) {
        const UcadCardGeom *card = &geom.cards[i];
        if (card->y + card->h <= view_top || card->y >= view_bot || card->w <= 0.0f) {
            continue;
        }
        float top = card->y < view_top ? view_top : card->y;
        float bot = card->y + card->h > view_bot ? view_bot : card->y + card->h;
        fill(frame, card->x, top, 1.0f, bot - top, black);
        fill(frame, card->x + card->w - 1.0f, top, 1.0f, bot - top, black);
        float rule = card->w * 0.95f;
        float rule_x = card->x + (card->w - rule) * 0.5f;
        if (card->y >= view_top && card->y < view_bot) {
            fill(frame, rule_x, card->y, rule, 1.0f, major);
        }
        if (card->y + card->h - 1.0f >= view_top && card->y + card->h <= view_bot + 1.0f) {
            fill(frame, rule_x, card->y + card->h - 1.0f, rule, 1.0f, major);
        }
        if (card->close_y + card->close_h > view_top && card->close_y < view_bot) {
            draw_mark(frame, card->close_x, card->close_y, card->close_w, card->close_h, scale, major);
        }
        if (card->kind == UCAD_CARD_LAYERS) {
            draw_layer_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_UNITS) {
            draw_units_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_HATCH) {
            draw_hatch_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_SETTINGS) {
            draw_settings_card(frame, card, shell, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_OSNAP) {
            draw_osnap_card(frame, card, shell, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_TEXT) {
            draw_text_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_LINE) {
            draw_line_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_DIM) {
            draw_dim_card(frame, card, shell, drawing, scale, view_top, view_bot);
            continue;
        }
        if (card->kind == UCAD_CARD_FILE) {
            draw_file_card(frame, card, shell, scale, view_top, view_bot);
            continue;
        }
        if (card->kind != UCAD_CARD_STYLE || !shell) {
            continue;
        }
        char names[48][64];
        char values[48][96];
        int count = 0;
        snprintf(names[count], sizeof names[count], "Style");
        values[count][0] = 0;
        count++;
        double ltscale = drawing && drawing->ltscale > 0.0 ? drawing->ltscale : 1.0;
        snprintf(names[count], sizeof names[count], "LTSCALE");
        snprintf(values[count], sizeof values[count], "%.6g", ltscale);
        count++;
        snprintf(names[count], sizeof names[count], "Lineweights");
        snprintf(values[count], sizeof values[count], "%s", drawing && drawing->lwdisplay ? "On" : "Off");
        count++;
        int nstyle = drawing ? drawing->style_count : 0;
        if (nstyle <= 0) {
            snprintf(names[count], sizeof names[count], "STANDARD");
            snprintf(values[count], sizeof values[count], "h 0  w 1  o 0");
            count++;
        } else {
            for (int s = 0; s < nstyle && count < 48; s++) {
                const UcadStyle *style = &drawing->styles[s];
                snprintf(names[count], sizeof names[count], "%s", style->name[0] ? style->name : "STANDARD");
                double width = style->width > 0.0 ? style->width : 1.0;
                snprintf(values[count], sizeof values[count], "h %.4g  w %.4g  o %.4g", style->height, width,
                         style->oblique);
                count++;
            }
        }
        UcadColor title_color = hex(0x9CDCFF);
        UcadColor name_color = hex(0xCCCCCC);
        UcadColor value_color = hex(0x8A8A8A);
        float value_scale = text_scale - scale / 6.0f;
        if (value_scale < 0.5f) {
            value_scale = 0.5f;
        }
        float value_h = 8.0f * value_scale;
        for (int r = 0; r < count; r++) {
            float ry = card->y + pad + (float)r * row_h;
            if (ry + text_h <= view_top || ry >= view_bot) {
                continue;
            }
            float right = r == 0 ? card->x + card->w - card->close_w : card->x + card->w - 8.0f * scale;
            float text_x = card->x + pad;
            if (r == 0) {
                text_box_bold(frame, text_x, ry, text_scale, title_color, names[r], card->x + 2.0f, view_top, right,
                              view_bot);
                continue;
            }
            if (ry >= view_top && ry + arrow <= view_bot) {
                draw_twistie(frame, text_x, ry, arrow, twistie, 0);
            }
            text_x += arrow;
            char label[80];
            snprintf(label, sizeof label, "%s: ", names[r]);
            text_box(frame, text_x, ry, text_scale, name_color, label, card->x + 2.0f, view_top, right, view_bot);
            text_x += ucad_text_width(label, text_scale);
            float value_y = ry + text_h - value_h;
            text_box(frame, text_x, value_y, value_scale, value_color, values[r], card->x + 2.0f, view_top, right,
                     view_bot);
        }
    }
    ui_clip_end();
    if (geom.gutter > 1.0f && geom.content_h > geom.y + geom.h - geom.body) {
        float view_h = geom.y + geom.h - geom.body;
        float gutter_x = geom.x + geom.w - geom.gutter;
        fill(frame, gutter_x, view_top, geom.gutter, view_h, paper);
        float thumb_h = view_h * (view_h / geom.content_h);
        float min_thumb = 12.0f * scale;
        if (thumb_h < min_thumb) {
            thumb_h = min_thumb;
        }
        if (thumb_h > view_h) {
            thumb_h = view_h;
        }
        float max_scroll = geom.content_h - view_h;
        float t = max_scroll > 0.0f ? geom.scroll / max_scroll : 0.0f;
        if (t < 0.0f) {
            t = 0.0f;
        }
        if (t > 1.0f) {
            t = 1.0f;
        }
        float thumb_y = view_top + t * (view_h - thumb_h);
        fill(frame, gutter_x + 2.0f * scale, thumb_y, geom.gutter - 4.0f * scale, thumb_h, thumb);
    }
}

/* The list fill is the same paper as the card. Drawn with the other rectangles,
   it sits under the card text and every solidity looks the same. These lists are
   recorded after the rest of the shell and submitted after those glyphs. */
static void draw_dropdowns(UcadFrame *frame, const UcadLayout *layout, const UcadShell *shell,
                           const UcadDrawing *drawing, float scale)
{
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    if (!geom.palette && !geom.units_menu) {
        return;
    }
    if (frame) {
        frame->overlay_rect = frame->rect_count;
        frame->overlay_line = frame->line_count;
        frame->overlay_tri = frame->tri_count;
        frame->overlay_glyph = frame->glyph_count;
    }
    draw_palette(frame, &geom, shell, drawing, scale);
    if (shell && shell->file_menu) {
        draw_file_menu(frame, &geom, shell, scale);
    } else if (shell && shell->dims_menu) {
        draw_dim_menu(frame, &geom, shell, drawing, scale);
    } else if (shell && shell->line_menu && shell->line_menu != UCAD_LINE_MENU_COLOR) {
        draw_line_menu(frame, &geom, shell, drawing, scale);
    } else if (shell && shell->text_menu) {
        draw_text_menu(frame, &geom, shell, drawing, scale);
    } else if (shell && shell->hatch_menu && shell->hatch_menu != UCAD_HATCH_MENU_COLOR) {
        draw_hatch_menu(frame, &geom, shell, drawing, scale);
    } else {
        draw_units_menu(frame, &geom, shell, drawing, scale);
    }
}

static void screen_stroke(UcadFrame *frame, UcadViewport viewport, float x0, float y0, float x1, float y1,
                          UcadColor color);

static int layer_not_drawn(const UcadDrawing *drawing, int layer)
{
    if (!drawing || layer < 0 || layer >= drawing->layer_count || !drawing->layers) {
        return 0;
    }
    return drawing->layers[layer].off || drawing->layers[layer].frozen;
}

static void accent_grip(UcadFrame *frame, const UcadView *view, UcadViewport viewport, double x, double y,
                        UcadColor accent)
{
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(view, viewport, x, y, &sx, &sy);
    if (sx < viewport.x || sy < viewport.y || sx > viewport.x + viewport.w || sy > viewport.y + viewport.h) {
        return;
    }
    fill(frame, (float)sx - 2.0f, (float)sy - 2.0f, 5.0f, 5.0f, accent);
}

static void draw_accent_line(UcadFrame *frame, const UcadView *view, UcadViewport viewport, double x0, double y0,
                             double x1, double y1, UcadColor accent)
{
    world_segment(frame, view, viewport, x0, y0, x1, y1, accent);
    accent_grip(frame, view, viewport, x0, y0, accent);
    accent_grip(frame, view, viewport, x1, y1, accent);
}

static void draw_selected_lines(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                                const UcadDrawing *drawing)
{
    if (!frame || !view || !drawing) {
        return;
    }
    UcadColor accent = hex(0x007ACC);
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || layer_not_drawn(drawing, entity->layer)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE) {
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            if (!ucad_line_world(entity, &x0, &y0, &x1, &y1)) {
                continue;
            }
            draw_accent_line(frame, view, viewport, x0, y0, x1, y1, accent);
            continue;
        }
        if (entity->kind == UCAD_ENT_CIRCLE) {
            double cx = 0.0;
            double cy = 0.0;
            double radius = 0.0;
            if (!ucad_circle_world(entity, &cx, &cy, &radius)) {
                continue;
            }
            accent_grip(frame, view, viewport, cx, cy, accent);
            accent_grip(frame, view, viewport, cx + radius, cy, accent);
            accent_grip(frame, view, viewport, cx - radius, cy, accent);
            accent_grip(frame, view, viewport, cx, cy + radius, accent);
            accent_grip(frame, view, viewport, cx, cy - radius, accent);
            continue;
        }
        if (entity->kind == UCAD_ENT_ARC) {
            double cx = 0.0;
            double cy = 0.0;
            double radius = 0.0;
            double a0 = 0.0;
            double a1 = 0.0;
            if (!ucad_arc_world(entity, &cx, &cy, &radius, &a0, &a1)) {
                continue;
            }
            double mid = (a0 + a1) * 0.5;
            accent_grip(frame, view, viewport, cx, cy, accent);
            accent_grip(frame, view, viewport, cx + radius * cos(a0), cy + radius * sin(a0), accent);
            accent_grip(frame, view, viewport, cx + radius * cos(a1), cy + radius * sin(a1), accent);
            accent_grip(frame, view, viewport, cx + radius * cos(mid), cy + radius * sin(mid), accent);
            continue;
        }
        if (entity->kind == UCAD_ENT_TEXT) {
            double ax = 0.0;
            double ay = 0.0;
            if (ucad_text_anchor(drawing, entity, &ax, &ay)) {
                accent_grip(frame, view, viewport, ax, ay, accent);
            }
            continue;
        }
        if (entity->kind == UCAD_ENT_DIM) {
            UcadDimGeom geom;
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            if (!ucad_dim_geom(drawing, entity, &geom) || !ucad_line_world(entity, &x0, &y0, &x1, &y1)) {
                continue;
            }
            draw_accent_line(frame, view, viewport, geom.ext0[0], geom.ext0[1], geom.ext0[2], geom.ext0[3], accent);
            draw_accent_line(frame, view, viewport, geom.ext1[0], geom.ext1[1], geom.ext1[2], geom.ext1[3], accent);
            draw_accent_line(frame, view, viewport, geom.dim[0], geom.dim[1], geom.dim[2], geom.dim[3], accent);
            accent_grip(frame, view, viewport, x0, y0, accent);
            accent_grip(frame, view, viewport, x1, y1, accent);
            accent_grip(frame, view, viewport, geom.text_x, geom.text_y, accent);
            continue;
        }
        if (entity->kind != UCAD_ENT_POLY) {
            continue;
        }
        int which = 0;
        int arc = 0;
        int any = 0;
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        double last_x = 0.0;
        double last_y = 0.0;
        while (ucad_poly_segment(drawing, i, which, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1)) {
            if (arc) {
                const int steps = 16;
                double px = x0;
                double py = y0;
                for (int step = 1; step <= steps; step++) {
                    double t = a0 + (a1 - a0) * ((double)step / (double)steps);
                    double qx = step == steps ? x1 : cx + radius * cos(t);
                    double qy = step == steps ? y1 : cy + radius * sin(t);
                    world_segment(frame, view, viewport, px, py, qx, qy, accent);
                    px = qx;
                    py = qy;
                }
            } else {
                world_segment(frame, view, viewport, x0, y0, x1, y1, accent);
            }
            accent_grip(frame, view, viewport, x0, y0, accent);
            last_x = x1;
            last_y = y1;
            any = 1;
            which++;
        }
        if (any) {
            accent_grip(frame, view, viewport, last_x, last_y, accent);
        }
    }
}

/* The first FILLET line uses the selection accent until the second object is chosen.
   Color and the selection set stay as they are, including through a radius prompt. */
static void draw_fillet_first(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                              const UcadDrawing *drawing, const UcadShell *shell)
{
    if (!frame || !view || !drawing || !shell || shell->pick_line < 0) {
        return;
    }
    int waiting = shell->pick_phase == UCAD_PICK_FILLET_SECOND ||
                  (shell->pick_phase == UCAD_PICK_FILLET_RADIUS && shell->fillet_back == UCAD_PICK_FILLET_SECOND);
    if (!waiting || shell->pick_line >= drawing->ent_count) {
        return;
    }
    const UcadEntity *entity = &drawing->entities[shell->pick_line];
    if (entity->selected || entity->kind != UCAD_ENT_LINE || entity->block_owned ||
        layer_not_drawn(drawing, entity->layer)) {
        return;
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    if (!ucad_line_world(entity, &x0, &y0, &x1, &y1)) {
        return;
    }
    draw_accent_line(frame, view, viewport, x0, y0, x1, y1, hex(0x007ACC));
}

static void screen_dashed(UcadFrame *frame, UcadViewport viewport, float x0, float y0, float x1, float y1,
                          UcadColor color)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = hypotf(dx, dy);
    if (!(len > 0.0f)) {
        return;
    }
    float ux = dx / len;
    float uy = dy / len;
    float pos = 0.0f;
    int on = 1;
    while (pos < len) {
        float next = pos + (on ? 6.0f : 4.0f);
        if (next > len) {
            next = len;
        }
        if (on) {
            screen_stroke(frame, viewport, x0 + ux * pos, y0 + uy * pos, x0 + ux * next, y0 + uy * next, color);
        }
        on = !on;
        pos = next;
    }
}

static void draw_select_box(UcadFrame *frame, UcadViewport viewport, const UcadShell *shell)
{
    if (!frame || !shell || !shell->sel_dragging) {
        return;
    }
    float left = shell->sel_x0 < shell->sel_x1 ? shell->sel_x0 : shell->sel_x1;
    float right = shell->sel_x0 < shell->sel_x1 ? shell->sel_x1 : shell->sel_x0;
    float top = shell->sel_y0 < shell->sel_y1 ? shell->sel_y0 : shell->sel_y1;
    float bottom = shell->sel_y0 < shell->sel_y1 ? shell->sel_y1 : shell->sel_y0;
    int crossing = shell->sel_x1 < shell->sel_x0;
    UcadColor color = crossing ? hex(0x6FCF97) : hex(0x007ACC);
    if (crossing) {
        screen_dashed(frame, viewport, left, top, right, top, color);
        screen_dashed(frame, viewport, right, top, right, bottom, color);
        screen_dashed(frame, viewport, right, bottom, left, bottom, color);
        screen_dashed(frame, viewport, left, bottom, left, top, color);
        return;
    }
    screen_stroke(frame, viewport, left, top, right, top, color);
    screen_stroke(frame, viewport, right, top, right, bottom, color);
    screen_stroke(frame, viewport, right, bottom, left, bottom, color);
    screen_stroke(frame, viewport, left, bottom, left, top, color);
}

static void screen_stroke(UcadFrame *frame, UcadViewport viewport, float x0, float y0, float x1, float y1,
                          UcadColor color)
{
    if (!ucad_clip_line(&x0, &y0, &x1, &y1, viewport.x, viewport.y, viewport.x + viewport.w,
                        viewport.y + viewport.h)) {
        return;
    }
    UcadLine line;
    line.x0 = x0;
    line.y0 = y0;
    line.x1 = x1;
    line.y1 = y1;
    line.color = color;
    ucad_frame_line(frame, line);
}

static void marker_loop(UcadFrame *frame, UcadViewport viewport, float cx, float cy, float radius,
                        UcadColor color)
{
    const int steps = 12;
    float px = cx + radius;
    float py = cy;
    for (int i = 1; i <= steps; i++) {
        float angle = (float)i * (6.28318530718f / (float)steps);
        float qx = cx + radius * cosf(angle);
        float qy = cy + radius * sinf(angle);
        screen_stroke(frame, viewport, px, py, qx, qy, color);
        px = qx;
        py = qy;
    }
}

static void marker_poly(UcadFrame *frame, UcadViewport viewport, float cx, float cy, const float *dx,
                        const float *dy, int count, UcadColor color)
{
    for (int i = 0; i < count; i++) {
        int next = (i + 1) % count;
        screen_stroke(frame, viewport, cx + dx[i], cy + dy[i], cx + dx[next], cy + dy[next], color);
    }
}

static void draw_osnap_marker(UcadFrame *frame, const UcadView *view, UcadViewport viewport, UcadSnap snap)
{
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(view, viewport, snap.x, snap.y, &sx, &sy);
    if (!isfinite(sx) || !isfinite(sy)) {
        return;
    }
    float cx = floorf((float)sx) + 0.5f;
    float cy = floorf((float)sy) + 0.5f;
    UcadColor color = hex(0xF0E040);
    float arm = 4.0f;
    if (snap.marker == UCAD_OSNAP_END) {
        float dx[4] = {-arm, arm, arm, -arm};
        float dy[4] = {-arm, -arm, arm, arm};
        marker_poly(frame, viewport, cx, cy, dx, dy, 4, color);
    } else if (snap.marker == UCAD_OSNAP_MID) {
        float dx[3] = {0.0f, -arm, arm};
        float dy[3] = {-arm, 3.0f, 3.0f};
        marker_poly(frame, viewport, cx, cy, dx, dy, 3, color);
    } else if (snap.marker == UCAD_OSNAP_CEN || snap.marker == UCAD_OSNAP_GCE) {
        marker_loop(frame, viewport, cx, cy, arm, color);
    } else if (snap.marker == UCAD_OSNAP_TAN) {
        float rad = arm * 0.7f;
        marker_loop(frame, viewport, cx, cy, rad, color);
        screen_stroke(frame, viewport, cx - rad, cy - rad, cx + rad, cy - rad, color);
    } else if (snap.marker == UCAD_OSNAP_PAR) {
        screen_stroke(frame, viewport, cx - arm, cy - 2.0f, cx + arm, cy - 2.0f, color);
        screen_stroke(frame, viewport, cx - arm, cy + 2.0f, cx + arm, cy + 2.0f, color);
    } else if (snap.marker == UCAD_OSNAP_NOD) {
        marker_loop(frame, viewport, cx, cy, arm, color);
        screen_stroke(frame, viewport, cx - arm, cy, cx + arm, cy, color);
        screen_stroke(frame, viewport, cx, cy - arm, cx, cy + arm, color);
    } else if (snap.marker == UCAD_OSNAP_QUA) {
        float dx[4] = {0.0f, arm, 0.0f, -arm};
        float dy[4] = {-arm, 0.0f, arm, 0.0f};
        marker_poly(frame, viewport, cx, cy, dx, dy, 4, color);
    } else if (snap.marker == UCAD_OSNAP_INT) {
        screen_stroke(frame, viewport, cx - arm, cy - arm, cx + arm, cy + arm, color);
        screen_stroke(frame, viewport, cx - arm, cy + arm, cx + arm, cy - arm, color);
    } else if (snap.marker == UCAD_OSNAP_NEA) {
        screen_stroke(frame, viewport, cx - 3.0f, cy - arm, cx + 3.0f, cy - arm, color);
        screen_stroke(frame, viewport, cx - 3.0f, cy + arm, cx + 3.0f, cy + arm, color);
        screen_stroke(frame, viewport, cx - 3.0f, cy - arm, cx + 3.0f, cy + arm, color);
        screen_stroke(frame, viewport, cx + 3.0f, cy - arm, cx - 3.0f, cy + arm, color);
    } else if (snap.marker == UCAD_OSNAP_PER) {
        screen_stroke(frame, viewport, cx, cy, cx + arm, cy, color);
        screen_stroke(frame, viewport, cx, cy, cx, cy - arm, color);
    } else if (snap.grid) {
        float plus = 2.5f;
        screen_stroke(frame, viewport, cx - plus, cy, cx + plus, cy, color);
        screen_stroke(frame, viewport, cx, cy - plus, cx, cy + plus, color);
    }
}

void ucad_scene_build(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                      const UcadLayout *layout, const UcadShell *shell,
                      const UcadTuning *tune, double cursor_wx, double cursor_wy,
                      int cursor_inside, double fps, const char *backend,
                      const UcadDrawing *drawing)
{
    ui_clip_end();
    if (frame) {
        frame->overlay_rect = -1;
        frame->overlay_line = -1;
        frame->overlay_tri = -1;
        frame->overlay_glyph = -1;
    }
    int intensity = 100;
    if (shell) {
        intensity = shell->grid_intensity;
    }
    if (intensity < 0) {
        intensity = 0;
    }
    if (intensity > 100) {
        intensity = 100;
    }
    if (intensity > 0) {
        build_grid(frame, jobs, view, layout->viewport, tune, intensity);
    }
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
    if (drawing && ucad_drawing_model_count(drawing) > 0) {
        ucad_drawing_draw(frame, view, layout->viewport, drawing);
    } else {
        UcadColor paper = hex(0xD4D4D4);
        world_segment(frame, view, layout->viewport, 0.0, 0.0, 10.0, 0.0, paper);
        world_segment(frame, view, layout->viewport, 10.0, 0.0, 10.0, 6.0, paper);
        world_segment(frame, view, layout->viewport, 10.0, 6.0, 0.0, 6.0, paper);
        world_segment(frame, view, layout->viewport, 0.0, 6.0, 0.0, 0.0, paper);
        world_segment(frame, view, layout->viewport, 0.0, 0.0, 10.0, 6.0, hex(0x569CD6));
    }
    if (drawing && shell) {
        draw_selected_lines(frame, view, layout->viewport, drawing);
        draw_fillet_first(frame, view, layout->viewport, drawing, shell);
    }
    if (drawing && shell && shell->label_entity >= 0) {
        draw_label_box(frame, view, layout->viewport, drawing, shell->label_entity);
    }
    if (shell && shell->sel_dragging) {
        draw_select_box(frame, layout->viewport, shell);
    }
    if (shell && cursor_inside &&
        (shell->draw_mode == UCAD_DRAW_LINE || shell->draw_mode == UCAD_DRAW_RECT ||
         shell->draw_mode == UCAD_DRAW_CIRCLE || shell->draw_mode == UCAD_DRAW_ARC)) {
        double aim_x = cursor_wx;
        double aim_y = cursor_wy;
        UcadSnap snap;
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, shell->draw_x, shell->draw_y,
                          shell->draw_points > 0, cursor_wx, cursor_wy, &snap);
        if (snap.use) {
            aim_x = snap.x;
            aim_y = snap.y;
        }
        UcadViewport viewport = layout->viewport;
        if (shell->draw_mode == UCAD_DRAW_ARC) {
            preview_arc(frame, view, viewport, shell, aim_x, aim_y, hex(0xFFFFFF));
        } else if (shell->draw_mode == UCAD_DRAW_CIRCLE) {
            preview_circle(frame, view, viewport, drawing, shell, aim_x, aim_y, hex(0xFFFFFF));
            int show_radius = shell->circle_kind == UCAD_CIRCLE_CENTER ||
                              shell->circle_kind == UCAD_CIRCLE_DIAMETER || shell->circle_kind == UCAD_CIRCLE_2P ||
                              (shell->circle_kind == UCAD_CIRCLE_TTR && shell->draw_points >= 2);
            if (shell->draw_points >= 1 && show_radius) {
                double radius = shell->circle_kind == UCAD_CIRCLE_2P
                                    ? hypot(aim_x - shell->draw_x0, aim_y - shell->draw_y0) * 0.5
                                    : hypot(aim_x - shell->draw_x, aim_y - shell->draw_y);
                if (shell->circle_kind == UCAD_CIRCLE_DIAMETER) {
                    radius *= 0.5;
                }
                char message[64];
                ucad_format_length(drawing, radius, message, sizeof message);
                double lx = shell->circle_kind == UCAD_CIRCLE_2P ? shell->draw_x0 : shell->draw_x;
                double ly = shell->circle_kind == UCAD_CIRCLE_2P ? shell->draw_y0 : shell->draw_y;
                draw_band_label(frame, view, viewport, lx, ly, aim_x, aim_y, message, layout->scale);
            }
        } else if (shell->draw_points >= 1) {
            UcadColor preview = hex(0xFFFFFF);
            if (shell->draw_mode == UCAD_DRAW_LINE) {
                world_segment(frame, view, viewport, shell->draw_x, shell->draw_y, aim_x, aim_y, preview);
                length_angle_label(frame, view, viewport, drawing, shell->draw_x, shell->draw_y, aim_x, aim_y, 0,
                                   layout->scale);
            } else {
                world_segment(frame, view, viewport, shell->draw_x0, shell->draw_y0, aim_x, shell->draw_y0,
                              preview);
                world_segment(frame, view, viewport, aim_x, shell->draw_y0, aim_x, aim_y, preview);
                world_segment(frame, view, viewport, aim_x, aim_y, shell->draw_x0, aim_y, preview);
                world_segment(frame, view, viewport, shell->draw_x0, aim_y, shell->draw_x0, shell->draw_y0,
                              preview);
                length_label(frame, view, viewport, drawing, shell->draw_x0, shell->draw_y0, aim_x, shell->draw_y0,
                             layout->scale);
                length_label(frame, view, viewport, drawing, aim_x, shell->draw_y0, aim_x, aim_y, layout->scale);
            }
        }
        if (snap.use && (snap.marker || snap.grid)) {
            draw_osnap_marker(frame, view, viewport, snap);
        }
    }
    if (shell && drawing && cursor_inside &&
        (shell->pick_phase == UCAD_PICK_MOVE_BASE || shell->pick_phase == UCAD_PICK_MOVE_SECOND ||
         shell->pick_phase == UCAD_PICK_MOVE_DISP || shell->pick_phase == UCAD_PICK_COPY_BASE ||
         shell->pick_phase == UCAD_PICK_COPY_SECOND || shell->pick_phase == UCAD_PICK_COPY_DISP ||
         shell->pick_phase == UCAD_PICK_MIRROR_FIRST || shell->pick_phase == UCAD_PICK_MIRROR_SECOND ||
         shell->pick_phase == UCAD_PICK_ROTATE_BASE || shell->pick_phase == UCAD_PICK_ROTATE_ANGLE ||
         shell->pick_phase == UCAD_PICK_ROTATE_REF || shell->pick_phase == UCAD_PICK_ROTATE_REF2 ||
         shell->pick_phase == UCAD_PICK_ROTATE_NEW || shell->pick_phase == UCAD_PICK_ROTATE_NEW1 ||
         shell->pick_phase == UCAD_PICK_ROTATE_NEW2)) {
        int phase = shell->pick_phase;
        int second = phase == UCAD_PICK_MOVE_SECOND || phase == UCAD_PICK_COPY_SECOND ||
                     phase == UCAD_PICK_MIRROR_SECOND || phase == UCAD_PICK_ROTATE_ANGLE ||
                     phase == UCAD_PICK_ROTATE_REF2 || phase == UCAD_PICK_ROTATE_NEW ||
                     phase == UCAD_PICK_ROTATE_NEW2;
        double from_x = shell->pick_x;
        double from_y = shell->pick_y;
        if (phase == UCAD_PICK_ROTATE_REF2 || phase == UCAD_PICK_ROTATE_NEW2) {
            from_x = shell->circle_x;
            from_y = shell->circle_y;
        }
        double aim_x = cursor_wx;
        double aim_y = cursor_wy;
        UcadSnap snap;
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, from_x, from_y, second, cursor_wx, cursor_wy,
                          &snap);
        if (snap.use) {
            aim_x = snap.x;
            aim_y = snap.y;
        }
        UcadViewport viewport = layout->viewport;
        if (second) {
            world_segment(frame, view, viewport, from_x, from_y, aim_x, aim_y, hex(0xFFFFFF));
            int angle_only = phase == UCAD_PICK_ROTATE_ANGLE || phase == UCAD_PICK_ROTATE_REF2 ||
                             phase == UCAD_PICK_ROTATE_NEW || phase == UCAD_PICK_ROTATE_NEW2;
            length_angle_label(frame, view, viewport, drawing, from_x, from_y, aim_x, aim_y, angle_only,
                               layout->scale);
        }
        if (snap.use && (snap.marker || snap.grid)) {
            draw_osnap_marker(frame, view, viewport, snap);
        }
    }
    if (shell && drawing && cursor_inside &&
        (shell->pick_phase == UCAD_PICK_DIM_FIRST || shell->pick_phase == UCAD_PICK_DIM_SECOND ||
         shell->pick_phase == UCAD_PICK_DIM_PLACE || shell->pick_phase == UCAD_PICK_DIM_ANGLE ||
         shell->pick_phase == UCAD_PICK_DIM_ANGLE2 || shell->pick_phase == UCAD_PICK_DIM_RADIUS_PLACE ||
         shell->pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_VERTEX ||
         shell->pick_phase == UCAD_PICK_DIM_ANGULAR_FIRST || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_SECOND ||
         shell->pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE)) {
        int phase = shell->pick_phase;
        double from_x = shell->pick_x;
        double from_y = shell->pick_y;
        int second = 0;
        if (phase == UCAD_PICK_DIM_SECOND || phase == UCAD_PICK_DIM_RADIUS_PLACE ||
            phase == UCAD_PICK_DIM_DIAMETER_PLACE || phase == UCAD_PICK_DIM_ANGULAR_FIRST ||
            phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
            second = 1;
        } else if (phase == UCAD_PICK_DIM_PLACE) {
            from_x = shell->circle_x;
            from_y = shell->circle_y;
            second = 1;
        } else if (phase == UCAD_PICK_DIM_ANGLE2) {
            from_x = shell->dim_ax;
            from_y = shell->dim_ay;
            second = 1;
        } else if (phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
            from_x = shell->circle_x;
            from_y = shell->circle_y;
            second = 1;
        }
        double aim_x = cursor_wx;
        double aim_y = cursor_wy;
        UcadSnap snap;
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, from_x, from_y, second, cursor_wx, cursor_wy,
                          &snap);
        if (snap.use) {
            aim_x = snap.x;
            aim_y = snap.y;
        }
        UcadViewport viewport = layout->viewport;
        if (phase == UCAD_PICK_DIM_PLACE) {
            ucad_dim_preview(frame, view, viewport, drawing, shell->pick_x, shell->pick_y, shell->circle_x,
                             shell->circle_y, aim_x, aim_y, shell->dim_lock, shell->dim_angle,
                             shell->dim_text[0] ? shell->dim_text : NULL);
        } else if (phase == UCAD_PICK_DIM_RADIUS_PLACE || phase == UCAD_PICK_DIM_DIAMETER_PLACE) {
            double qx = aim_x;
            double qy = aim_y;
            double radius = hypot(shell->circle_x - shell->pick_x, shell->circle_y - shell->pick_y);
            clamp_radial_aim(shell, &qx, &qy);
            if (phase == UCAD_PICK_DIM_DIAMETER_PLACE) {
                ucad_dim_diameter_preview(frame, view, viewport, drawing, shell->pick_x, shell->pick_y, radius, qx,
                                          qy, shell->dim_text[0] ? shell->dim_text : NULL);
            } else {
                ucad_dim_radius_preview(frame, view, viewport, drawing, shell->pick_x, shell->pick_y, radius, qx, qy,
                                        shell->dim_text[0] ? shell->dim_text : NULL);
            }
        } else if (phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
            ucad_dim_angular_preview(frame, view, viewport, drawing, shell->pick_x, shell->pick_y, shell->circle_x,
                                     shell->circle_y, shell->dim_ax, shell->dim_ay, aim_x, aim_y, shell->dim_lock,
                                     shell->dim_text[0] ? shell->dim_text : NULL);
        } else if (phase == UCAD_PICK_DIM_ANGLE2 || phase == UCAD_PICK_DIM_ANGULAR_FIRST ||
                   phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
            world_segment(frame, view, viewport, from_x, from_y, aim_x, aim_y, hex(0xFFFFFF));
        }
        if (snap.use && (snap.marker || snap.grid)) {
            draw_osnap_marker(frame, view, viewport, snap);
        }
    }
    draw_shell(frame, layout, shell, tune, view, drawing, cursor_wx, cursor_wy, cursor_inside, fps,
               backend);
}
