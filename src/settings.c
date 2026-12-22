#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int clamp_percent(int value)
{
    if (value < 0) {
        return 0;
    }
    if (value > 100) {
        return 100;
    }
    return value;
}

static float panel_text_scale(float scale)
{
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    return text_scale;
}

int ucad_settings_row_count(int open_mask)
{
    int count = 2;
    if (open_mask & UCAD_SETTINGS_OPEN_APPEAR) {
        count += 2;
    }
    return count;
}

int ucad_settings_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_SETTINGS_APPEAR;
    }
    if (open_mask & UCAD_SETTINGS_OPEN_APPEAR) {
        if (row == at++) {
            return UCAD_SETTINGS_GRID;
        }
        if (row == at++) {
            return UCAD_SETTINGS_MENU;
        }
    }
    return 0;
}

void ucad_settings_boxes(float scale, float card_x, UcadUnitsBoxes *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float text_scale = panel_text_scale(scale);
    float value_scale = text_scale - scale / 6.0f;
    if (value_scale < 0.5f) {
        value_scale = 0.5f;
    }
    float text_h = 8.0f * text_scale;
    float value_h = 8.0f * value_scale;
    float pad = 8.0f * scale;
    UcadUnitsBoxes hatch;
    UcadUnitsBoxes units;
    ucad_hatch_boxes(scale, card_x, &hatch);
    ucad_units_boxes(scale, card_x, &units);
    float box_w = hatch.box_w > units.box_w ? hatch.box_w : units.box_w;
    static const char *row_labels[] = {"Grid intensity: ", "Dropdown transparency: "};
    float label_w = 0.0f;
    for (int i = 0; i < 2; i++) {
        float text_w = ucad_text_width(row_labels[i], text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Global settings", text_scale);
    float section = card_x + pad + text_h + ucad_text_width("Appearance", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    if (section + pad > right) {
        right = section + pad;
    }
    out->row_h = text_h + 4.0f * scale;
    out->pad = pad;
    out->text_scale = text_scale;
    out->value_scale = value_scale;
    out->text_h = text_h;
    out->value_h = value_h;
    out->indent = text_h;
    out->box_x = box_x;
    out->box_w = box_w;
    out->box_h = value_h + 4.0f * scale;
    if (out->box_h > out->row_h - scale) {
        out->box_h = out->row_h - scale;
    }
    out->arrow = value_h;
    out->width = right - card_x;
}

void ucad_slider_geom(float box_x, float box_y, float box_w, float box_h, float scale, float value_scale,
                      int value, int percent, UcadSliderGeom *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    if (value_scale < 0.5f) {
        value_scale = 0.5f;
    }
    value = clamp_percent(value);
    /* Same height and knob as the hatch switch. The track fills the rest of the value box. */
    float height = box_h * 0.62f;
    if (height < 8.0f * scale && box_h >= 8.0f * scale) {
        height = 8.0f * scale;
    }
    if (box_h > 0.0f && height > box_h) {
        height = box_h;
    }
    if (height < 4.0f * scale) {
        height = 4.0f * scale;
    }
    float margin = scale;
    if (margin > height * 0.18f) {
        margin = height * 0.18f;
    }
    float radius = height * 0.5f - margin;
    if (radius < height * 0.28f) {
        radius = height * 0.28f;
    }
    float reserved = ucad_text_width("100%", value_scale);
    float gap = 4.0f * scale;
    float width = box_w - gap - reserved;
    float min_track = height;
    if (width < min_track) {
        width = box_w * 0.62f;
        if (width < min_track * 0.5f) {
            width = box_w > 0.0f ? box_w * 0.5f : min_track;
        }
        float remain = box_w - width;
        gap = remain * 0.25f;
        if (gap < 0.0f) {
            gap = 0.0f;
        }
        reserved = box_w - width - gap;
        if (reserved < 0.0f) {
            reserved = 0.0f;
            gap = 0.0f;
            width = box_w;
        }
    }
    float y = box_y + (box_h - height) * 0.5f;
    float span = width - 2.0f * margin - 2.0f * radius;
    if (span < 0.0f) {
        span = 0.0f;
    }
    float t = (float)value / 100.0f;
    float zero_x = box_x + margin + radius;
    float cx = zero_x + t * span;
    if (percent) {
        snprintf(out->text, sizeof out->text, "%d%%", value);
    } else {
        snprintf(out->text, sizeof out->text, "%d", value);
    }
    float text_w = ucad_text_width(out->text, value_scale);
    out->x = box_x;
    out->y = y;
    out->w = width;
    out->h = height;
    out->knob_x = cx;
    out->knob_y = y + height * 0.5f;
    out->knob_r = radius;
    out->zero_x = zero_x;
    out->span = span;
    out->value_x = box_x + box_w - text_w;
    out->value_y = box_y + 2.0f * scale;
    out->gap = gap;
    out->reserved = reserved;
}

int ucad_slider_value_at(const UcadSliderGeom *slider, float x)
{
    if (!slider || !(slider->span > 0.0f)) {
        return 0;
    }
    float t = (x - slider->zero_x) / slider->span;
    if (t < 0.0f) {
        t = 0.0f;
    }
    if (t > 1.0f) {
        t = 1.0f;
    }
    int value = (int)floorf(t * 100.0f + 0.5f);
    return clamp_percent(value);
}

void ucad_shell_show_settings(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_SETTINGS) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_SETTINGS;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->settings_drag = 0;
}

void ucad_settings_click(UcadShell *shell, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_SETTINGS_APPEAR) {
        shell->settings_open ^= UCAD_SETTINGS_OPEN_APPEAR;
        shell->settings_drag = 0;
        return;
    }
    int value = clamp_percent(hit->value);
    if (hit->part == UCAD_SETTINGS_GRID) {
        shell->grid_intensity = value;
        shell->settings_drag = UCAD_SETTINGS_GRID;
        return;
    }
    if (hit->part == UCAD_SETTINGS_MENU) {
        shell->menu_opacity = value;
        shell->settings_drag = UCAD_SETTINGS_MENU;
    }
}

void ucad_settings_drag(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, float x)
{
    if (!shell) {
        return;
    }
    int kind = shell->settings_drag;
    if (kind != UCAD_SETTINGS_GRID && kind != UCAD_SETTINGS_MENU) {
        return;
    }
    float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
    float card_x = 0.0f;
    if (layout) {
        UcadPanelGeom geom;
        ucad_panel_geometry(shell, layout, drawing, &geom);
        for (int i = 0; i < geom.ncard; i++) {
            if (geom.cards[i].kind == UCAD_CARD_SETTINGS) {
                card_x = geom.cards[i].x;
            }
        }
    }
    UcadUnitsBoxes boxes;
    ucad_settings_boxes(scale, card_x, &boxes);
    UcadSliderGeom slider;
    ucad_slider_geom(boxes.box_x, 0.0f, boxes.box_w, boxes.box_h, scale, boxes.value_scale, 0,
                     kind == UCAD_SETTINGS_MENU, &slider);
    int value = ucad_slider_value_at(&slider, x);
    if (kind == UCAD_SETTINGS_GRID) {
        shell->grid_intensity = value;
    } else {
        shell->menu_opacity = value;
    }
}
