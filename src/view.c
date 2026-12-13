#include "ucad.h"

#include <math.h>

float ucad_srgb_to_linear(float channel)
{
    if (channel <= 0.04045f) {
        return channel / 12.92f;
    }
    return powf((channel + 0.055f) / 1.055f, 2.4f);
}

void ucad_view_init(UcadView *view, double pixels_per_unit)
{
    view->center_x = 0.0;
    view->center_y = 0.0;
    view->target_center_x = 0.0;
    view->target_center_y = 0.0;
    view->pixels_per_unit = pixels_per_unit;
    view->target_log_ppu = log(pixels_per_unit);
}

void ucad_view_screen_to_world(const UcadView *view, UcadViewport vp,
                               double sx, double sy, double *wx, double *wy)
{
    double cx = (double)vp.x + (double)vp.w * 0.5;
    double cy = (double)vp.y + (double)vp.h * 0.5;
    *wx = view->center_x + (sx - cx) / view->pixels_per_unit;
    *wy = view->center_y - (sy - cy) / view->pixels_per_unit;
}

void ucad_view_world_to_screen(const UcadView *view, UcadViewport vp,
                               double wx, double wy, double *sx, double *sy)
{
    double cx = (double)vp.x + (double)vp.w * 0.5;
    double cy = (double)vp.y + (double)vp.h * 0.5;
    *sx = cx + (wx - view->center_x) * view->pixels_per_unit;
    *sy = cy - (wy - view->center_y) * view->pixels_per_unit;
}

void ucad_scroll_to_pixels(const UcadTuning *tune, double dx, double dy, int precise,
                           double *out_dx, double *out_dy)
{
    (void)tune;
    double scale = precise ? 1.0 : UCAD_NOTCH_PAN_PX;
    *out_dx = dx * scale;
    *out_dy = dy * scale;
}

static double clamp_ppu(double ppu, const UcadTuning *tune)
{
    if (ppu < tune->min_pixels_per_unit) {
        return tune->min_pixels_per_unit;
    }
    if (ppu > tune->max_pixels_per_unit) {
        return tune->max_pixels_per_unit;
    }
    return ppu;
}

static double zoomfactor_clamped(const UcadTuning *tune)
{
    double zf = tune->zoomfactor;
    if (!(zf >= UCAD_ZOOMFACTOR_MIN)) {
        zf = UCAD_ZOOMFACTOR_MIN;
    }
    if (zf > UCAD_ZOOMFACTOR_MAX) {
        zf = UCAD_ZOOMFACTOR_MAX;
    }
    return zf;
}

double ucad_zoomfactor_scale(const UcadTuning *tune, double lines)
{
    double step = 1.0 + zoomfactor_clamped(tune) / 100.0;
    return pow(step, lines);
}

double ucad_zoomfactor_precise_gain(const UcadTuning *tune)
{
    /* 60 is the AutoCAD default, one notch of 1.6x. That gain is exactly 1. */
    double step = 1.0 + zoomfactor_clamped(tune) / 100.0;
    return log(step) / log(1.6);
}

static void zoom_about_cursor(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                              double factor, const UcadTuning *tune)
{
    if (!(factor > 0.0)) {
        return;
    }
    double old_ppu = exp(view->target_log_ppu);
    if (!(old_ppu > 0.0)) {
        return;
    }
    double new_ppu = clamp_ppu(old_ppu * factor, tune);
    if (!(new_ppu > 0.0)) {
        return;
    }
    /* Anchor on the target view so a smoothed zoom still settles under the cursor. */
    double cx = (double)vp.x + (double)vp.w * 0.5;
    double cy = (double)vp.y + (double)vp.h * 0.5;
    double wx = view->target_center_x + (cursor_x - cx) / old_ppu;
    double wy = view->target_center_y - (cursor_y - cy) / old_ppu;
    view->target_log_ppu = log(new_ppu);
    view->target_center_x = wx - (cursor_x - cx) / new_ppu;
    view->target_center_y = wy + (cursor_y - cy) / new_ppu;
}

void ucad_view_zoom_at(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                       double scroll_up_px, const UcadTuning *tune)
{
    zoom_about_cursor(view, vp, cursor_x, cursor_y, exp(scroll_up_px * tune->zoom_per_pixel), tune);
}

void ucad_view_zoom_by(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                       double factor, const UcadTuning *tune)
{
    zoom_about_cursor(view, vp, cursor_x, cursor_y, factor, tune);
}

void ucad_view_fit(UcadView *view, double min_x, double min_y, double max_x, double max_y,
                   float width_px, float height_px, const UcadTuning *tune)
{
    if (!view || !tune || !(width_px > 0.0f) || !(height_px > 0.0f)) {
        return;
    }
    if (max_x < min_x) {
        double swap = min_x;
        min_x = max_x;
        max_x = swap;
    }
    if (max_y < min_y) {
        double swap = min_y;
        min_y = max_y;
        max_y = swap;
    }
    /* A point or a flat line still needs a finite scale. Expand about the center. */
    if (max_x - min_x < 1.0e-9) {
        min_x -= 0.5;
        max_x += 0.5;
    }
    if (max_y - min_y < 1.0e-9) {
        min_y -= 0.5;
        max_y += 0.5;
    }
    /* 2.5% on each side. The center stays the midpoint of the geometry. */
    double dx = (max_x - min_x) * 1.05;
    double dy = (max_y - min_y) * 1.05;
    double ppu_x = (double)width_px / dx;
    double ppu_y = (double)height_px / dy;
    double ppu = ppu_x < ppu_y ? ppu_x : ppu_y;
    ucad_view_set_ppu(view, ppu, tune);
    ucad_view_set_center(view, (min_x + max_x) * 0.5, (min_y + max_y) * 0.5);
}

void ucad_view_pan_pixels(UcadView *view, double dx_right_px, double dy_up_px,
                          const UcadTuning *tune)
{
    double ppu = exp(view->target_log_ppu);
    double gain = tune->pan_gain;
    view->target_center_x -= dx_right_px * gain / ppu;
    view->target_center_y -= dy_up_px * gain / ppu;
}

void ucad_view_smooth(UcadView *view, double dt_sec, const UcadTuning *tune)
{
    if (tune->smooth_tau_sec <= 0.0) {
        view->center_x = view->target_center_x;
        view->center_y = view->target_center_y;
        view->pixels_per_unit = exp(view->target_log_ppu);
        return;
    }
    if (dt_sec <= 0.0) {
        return;
    }
    double alpha = 1.0 - exp(-dt_sec / tune->smooth_tau_sec);
    view->center_x += (view->target_center_x - view->center_x) * alpha;
    view->center_y += (view->target_center_y - view->center_y) * alpha;
    double log_ppu = log(view->pixels_per_unit);
    log_ppu += (view->target_log_ppu - log_ppu) * alpha;
    view->pixels_per_unit = exp(log_ppu);
}

void ucad_view_set_ppu(UcadView *view, double pixels_per_unit, const UcadTuning *tune)
{
    view->target_log_ppu = log(clamp_ppu(pixels_per_unit, tune));
}

void ucad_view_set_center(UcadView *view, double x, double y)
{
    view->target_center_x = x;
    view->target_center_y = y;
}

void ucad_view_scale_by(UcadView *view, double factor)
{
    if (factor <= 0.0) {
        return;
    }
    view->pixels_per_unit *= factor;
    view->target_log_ppu += log(factor);
}

int ucad_clip_line(float *x0, float *y0, float *x1, float *y1,
                   float xmin, float ymin, float xmax, float ymax)
{
    float ax = *x0;
    float ay = *y0;
    float bx = *x1;
    float by = *y1;
    int accept = 0;
    for (int i = 0; i < 16; i++) {
        int out0 = 0;
        int out1 = 0;
        if (ax < xmin) out0 |= 1;
        if (ax > xmax) out0 |= 2;
        if (ay < ymin) out0 |= 4;
        if (ay > ymax) out0 |= 8;
        if (bx < xmin) out1 |= 1;
        if (bx > xmax) out1 |= 2;
        if (by < ymin) out1 |= 4;
        if (by > ymax) out1 |= 8;
        if ((out0 | out1) == 0) {
            accept = 1;
            break;
        }
        if (out0 & out1) {
            break;
        }
        int out = out0 ? out0 : out1;
        float x = 0.0f;
        float y = 0.0f;
        if (out & 8) {
            x = ax + (bx - ax) * (ymax - ay) / (by - ay);
            y = ymax;
        } else if (out & 4) {
            x = ax + (bx - ax) * (ymin - ay) / (by - ay);
            y = ymin;
        } else if (out & 2) {
            y = ay + (by - ay) * (xmax - ax) / (bx - ax);
            x = xmax;
        } else {
            y = ay + (by - ay) * (xmin - ax) / (bx - ax);
            x = xmin;
        }
        if (out == out0) {
            ax = x;
            ay = y;
        } else {
            bx = x;
            by = y;
        }
    }
    if (!accept) {
        return 0;
    }
    *x0 = ax;
    *y0 = ay;
    *x1 = bx;
    *y1 = by;
    return 1;
}
