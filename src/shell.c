#include "ucad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct FilletUndo {
    struct FilletUndo *next;
    int modified;
    int count;
    int index[2];
    UcadEntity before[2];
    int arc;
} FilletUndo;

void ucad_shell_set_aim(UcadShell *shell, double x, double y)
{
    if (!shell || !isfinite(x) || !isfinite(y)) {
        return;
    }
    shell->aim_x = x;
    shell->aim_y = y;
    shell->aim_valid = 1;
}

void ucad_shell_init(UcadShell *shell)
{
    memset(shell, 0, sizeof(*shell));
    shell->osnap_on = 1;
    shell->osnap_modes = UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN;
    shell->grid_spacing = 1.0;
    shell->panel_reveal = -1;
    shell->label_entity = -1;
    shell->label_line = -1;
    shell->pick_line = -1;
    shell->fillet_trim = 1;
    shell->history_limit = UCAD_HISTORY_MAX;
    shell->history_browse = -1;
    shell->grid_intensity = 100;
    shell->menu_opacity = 95;
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        shell->status_show[i] = 1;
    }
    shell->settings_open = UCAD_SETTINGS_OPEN_APPEAR;
    shell->text_open = UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI;
    shell->line_open = UCAD_LINE_OPEN_APPEAR | UCAD_LINE_OPEN_SCALE;
    shell->dims_open = UCAD_DIM_OPEN_APPEAR | UCAD_DIM_OPEN_LAYER;
    shell->file_open = UCAD_FILE_OPEN_FILE;
    shell->dim_lock = -1;
    snprintf(shell->status, sizeof shell->status, "Ready");
}

void ucad_shell_drop_fillet(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    FilletUndo *node = shell->fillet_undo;
    while (node) {
        FilletUndo *next = node->next;
        free(node);
        node = next;
    }
    shell->fillet_undo = NULL;
}

static void clear_fillet_session(UcadShell *shell)
{
    ucad_shell_drop_fillet(shell);
    shell->fillet_multiple = 0;
    shell->fillet_back = 0;
    shell->fillet_done = 0;
}

typedef struct CopyUndo {
    struct CopyUndo *next;
    int modified;
    int first;
    int count;
} CopyUndo;

static void clear_copy_undo(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    CopyUndo *node = shell->copy_undo;
    while (node) {
        CopyUndo *next = node->next;
        free(node);
        node = next;
    }
    shell->copy_undo = NULL;
}

enum { UCAD_LABEL_PICK_PX = 6 };

static int label_pointer(const UcadView *view, UcadViewport viewport, double sx, double sy, double *wx, double *wy,
                         double *pad)
{
    if (!view || !(view->pixels_per_unit > 0.0) || !isfinite(view->pixels_per_unit)) {
        return 0;
    }
    ucad_view_screen_to_world(view, viewport, sx, sy, wx, wy);
    *pad = (double)UCAD_LABEL_PICK_PX / view->pixels_per_unit;
    return 1;
}

void ucad_shell_label_press(UcadShell *shell, UcadDrawing *drawing, const UcadView *view, UcadViewport viewport,
                            double sx, double sy)
{
    if (!shell || !drawing) {
        return;
    }
    if (shell->label_phase == 2) {
        return;
    }
    double wx = 0.0;
    double wy = 0.0;
    double pad = 0.0;
    if (!label_pointer(view, viewport, sx, sy, &wx, &wy, &pad)) {
        return;
    }
    if (shell->label_phase == 1) {
        int line = ucad_line_at(drawing, wx, wy, pad);
        if (line < 0) {
            snprintf(shell->status, sizeof shell->status, "No line");
            return;
        }
        shell->label_line = line;
        shell->label_phase = 2;
        shell->label_drag = 0;
        shell->command_open = 1;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        snprintf(shell->status, sizeof shell->status, "Enter label text:");
        return;
    }
    int hit = ucad_line_label_at(drawing, wx, wy, pad);
    if (hit >= 0) {
        shell->label_entity = hit;
        shell->label_drag = 1;
    } else {
        shell->label_entity = -1;
        shell->label_drag = 0;
    }
}

void ucad_shell_label_drag(UcadShell *shell, UcadDrawing *drawing, const UcadView *view, UcadViewport viewport,
                           double sx, double sy)
{
    if (!shell || !shell->label_drag || shell->label_entity < 0 || !drawing) {
        return;
    }
    double wx = 0.0;
    double wy = 0.0;
    double pad = 0.0;
    if (!label_pointer(view, viewport, sx, sy, &wx, &wy, &pad)) {
        return;
    }
    ucad_line_label_move(drawing, shell->label_entity, wx, wy, view->pixels_per_unit, (double)UCAD_LABEL_PICK_PX);
}

void ucad_shell_label_release(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    shell->label_drag = 0;
}

static float snap(float logical, float scale)
{
    return roundf(logical * scale);
}

float ucad_chrome_gap(float scale)
{
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float gap = snap(8.0f, scale);
    if (gap < 1.0f) {
        gap = 1.0f;
    }
    return gap;
}

void ucad_layout_build(UcadLayout *layout, float width_px, float height_px, float scale,
                       int command_open, float panel_px)
{
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float gap = ucad_chrome_gap(scale);
    float activity = snap(48.0f, scale);
    float tabs = snap(35.0f, scale);
    float status = snap(22.0f, scale);
    float command = command_open ? snap(28.0f, scale) : 0.0f;
    if (width_px < gap * 2.0f + 1.0f || height_px < gap * 2.0f + 1.0f) {
        gap = 0.0f;
    }
    float inner_w = width_px - gap * 2.0f;
    float inner_h = height_px - gap * 2.0f;
    if (inner_w < 0.0f) {
        inner_w = 0.0f;
    }
    if (inner_h < 0.0f) {
        inner_h = 0.0f;
    }
    if (activity > inner_w) {
        activity = inner_w;
    }
    float seams = gap;
    if (tabs > 0.0f) {
        seams += gap;
    }
    if (command > 0.0f) {
        seams += gap;
    }
    if (tabs + status + command + seams > inner_h) {
        tabs = 0.0f;
        command = 0.0f;
    }
    float panel = panel_px > 0.0f ? panel_px : 0.0f;
    float side = activity > 0.0f ? gap : 0.0f;
    float splitter = panel > 0.0f ? gap : 0.0f;
    float main_w = inner_w - activity - side - splitter - panel;
    if (main_w < 0.0f) {
        panel += main_w;
        if (panel < 0.0f) {
            panel = 0.0f;
        }
        splitter = panel > 0.0f ? gap : 0.0f;
        main_w = inner_w - activity - side - splitter - panel;
        if (main_w < 0.0f) {
            main_w = 0.0f;
        }
    }
    float status_h = status;
    if (status_h > inner_h) {
        status_h = inner_h;
    }
    layout->scale = scale;
    layout->status.x = gap;
    layout->status.y = gap + inner_h - status_h;
    layout->status.w = inner_w;
    layout->status.h = status_h;
    layout->activity.x = gap;
    layout->activity.y = gap;
    layout->activity.w = activity;
    layout->activity.h = layout->status.y - gap - gap;
    if (layout->activity.h < 0.0f) {
        layout->activity.h = 0.0f;
    }
    float main_x = gap + activity + side;
    float panel_x = gap + inner_w - panel;
    layout->tabs.x = main_x;
    layout->tabs.y = gap;
    layout->tabs.w = main_w;
    layout->tabs.h = tabs;
    float view_y = gap + tabs;
    if (tabs > 0.0f) {
        view_y += gap;
    }
    float stack_bot = layout->status.y - gap;
    layout->command.x = main_x;
    layout->command.w = main_w;
    if (command > 0.0f) {
        layout->command.h = command;
        layout->command.y = stack_bot - command;
    } else {
        layout->command.h = 0.0f;
        layout->command.y = stack_bot;
    }
    float view_bot = command > 0.0f ? layout->command.y - gap : stack_bot;
    layout->viewport.x = main_x;
    layout->viewport.y = view_y;
    layout->viewport.w = main_w;
    layout->viewport.h = view_bot - view_y;
    if (layout->viewport.h < 0.0f) {
        layout->viewport.h = 0.0f;
    }
    if (layout->command.h > 0.0f && layout->command.y < layout->viewport.y) {
        layout->command.y = layout->viewport.y;
    }
    layout->panel.x = panel > 0.0f ? panel_x : gap + inner_w;
    layout->panel.y = gap;
    layout->panel.w = panel;
    layout->panel.h = layout->activity.h;
}

enum { PANEL_ROW_CAP = 48 };

typedef struct PanelRows {
    char name[PANEL_ROW_CAP][64];
    char value[PANEL_ROW_CAP][96];
    int count;
    int weight_row;
} PanelRows;

static void panel_add_row(PanelRows *rows, const char *name, const char *value)
{
    if (!rows || rows->count >= PANEL_ROW_CAP) {
        return;
    }
    snprintf(rows->name[rows->count], sizeof rows->name[rows->count], "%s", name ? name : "");
    snprintf(rows->value[rows->count], sizeof rows->value[rows->count], "%s", value ? value : "");
    rows->count++;
}

static void style_rows(const UcadDrawing *drawing, PanelRows *rows)
{
    memset(rows, 0, sizeof *rows);
    rows->weight_row = -1;
    panel_add_row(rows, "Style", "");
    double ltscale = drawing && drawing->ltscale > 0.0 ? drawing->ltscale : 1.0;
    char value[96];
    snprintf(value, sizeof value, "%.6g", ltscale);
    panel_add_row(rows, "LTSCALE", value);
    rows->weight_row = rows->count;
    panel_add_row(rows, "Lineweights", drawing && drawing->lwdisplay ? "On" : "Off");
    int nstyle = drawing ? drawing->style_count : 0;
    if (nstyle <= 0) {
        panel_add_row(rows, "STANDARD", "h 0  w 1  o 0");
        return;
    }
    for (int i = 0; i < nstyle && rows->count < PANEL_ROW_CAP; i++) {
        const UcadStyle *style = &drawing->styles[i];
        char name[32];
        snprintf(name, sizeof name, "%s", style->name[0] ? style->name : "STANDARD");
        double width = style->width > 0.0 ? style->width : 1.0;
        snprintf(value, sizeof value, "h %.4g  w %.4g  o %.4g", style->height, width, style->oblique);
        panel_add_row(rows, name, value);
    }
}

static float panel_text_scale(float scale)
{
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    return text_scale;
}

void ucad_layer_boxes(float scale, float card_x, UcadLayerBoxes *out)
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
    float gap = 4.0f * scale;
    float icon = text_h * 0.85f;
    if (icon < 10.0f * scale) {
        icon = 10.0f * scale;
    }
    float swatch = text_h * 0.7f;
    if (swatch < 8.0f * scale) {
        swatch = 8.0f * scale;
    }
    char sample[20];
    memset(sample, 'M', 13);
    memcpy(sample + 13, "...", 4);
    float name_w = ucad_text_width(sample, text_scale);
    float hex_w = ucad_text_width(" #FFFFFF", value_scale);
    float ltype_w = ucad_text_width("Continuous", value_scale);
    float weight_w = ucad_text_width("2.11 mm", value_scale);
    float x = card_x + 8.0f * scale;
    out->pad = 8.0f * scale;
    out->text_scale = text_scale;
    out->value_scale = value_scale;
    out->text_h = text_h;
    out->row_h = text_h + 4.0f * scale;
    out->active_x = x;
    out->active_w = text_h;
    x += text_h + gap;
    out->name_x = x;
    out->name_w = name_w;
    x += name_w + gap;
    out->bulb_x = x;
    out->bulb_w = icon;
    x += icon + gap;
    out->swatch_x = x;
    out->swatch_s = swatch;
    x += swatch + gap * 0.5f;
    out->hex_x = x;
    out->hex_w = hex_w;
    x += hex_w + gap;
    out->ltype_x = x;
    out->ltype_w = ltype_w;
    x += ltype_w + gap;
    out->weight_x = x;
    out->weight_w = weight_w;
    x += weight_w + 8.0f * scale;
    out->width = x - card_x;
    float title_w = ucad_text_width("Layers", text_scale);
    float icon_x = card_x + 8.0f * scale + title_w + gap;
    out->add_x = icon_x;
    out->add_w = icon;
    out->remove_x = icon_x + icon + gap * 0.5f;
    out->remove_w = icon;
}

int ucad_units_row_count(int open_mask)
{
    int count = 6;
    if (open_mask & UCAD_UNITS_OPEN_LENGTH) {
        count += 2;
    }
    if (open_mask & UCAD_UNITS_OPEN_ANGLE) {
        count += 2;
    }
    if (open_mask & UCAD_UNITS_OPEN_INSERT) {
        count += 1;
    }
    if (open_mask & UCAD_UNITS_OPEN_DIR) {
        count += 2;
    }
    if (open_mask & UCAD_UNITS_OPEN_LIGHT) {
        count += 1;
    }
    return count;
}

int ucad_units_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_UNITS_LENGTH;
    }
    if (open_mask & UCAD_UNITS_OPEN_LENGTH) {
        if (row == at++) {
            return UCAD_UNITS_LTYPE;
        }
        if (row == at++) {
            return UCAD_UNITS_LPREC;
        }
    }
    if (row == at++) {
        return UCAD_UNITS_ANGLE;
    }
    if (open_mask & UCAD_UNITS_OPEN_ANGLE) {
        if (row == at++) {
            return UCAD_UNITS_ATYPE;
        }
        if (row == at++) {
            return UCAD_UNITS_APREC;
        }
    }
    if (row == at++) {
        return UCAD_UNITS_INSERT;
    }
    if (open_mask & UCAD_UNITS_OPEN_INSERT) {
        if (row == at++) {
            return UCAD_UNITS_INSUNITS;
        }
    }
    if (row == at++) {
        return UCAD_UNITS_DIR;
    }
    if (open_mask & UCAD_UNITS_OPEN_DIR) {
        if (row == at++) {
            return UCAD_UNITS_BASE;
        }
        if (row == at++) {
            return UCAD_UNITS_CUSTOM;
        }
    }
    if (row == at++) {
        return UCAD_UNITS_LIGHT;
    }
    if (open_mask & UCAD_UNITS_OPEN_LIGHT && row == at) {
        return UCAD_UNITS_LIGHTING;
    }
    return 0;
}

int ucad_units_menu_for(int kind)
{
    if (kind == UCAD_UNITS_LTYPE) {
        return UCAD_UNITS_MENU_LTYPE;
    }
    if (kind == UCAD_UNITS_LPREC) {
        return UCAD_UNITS_MENU_LPREC;
    }
    if (kind == UCAD_UNITS_ATYPE) {
        return UCAD_UNITS_MENU_ATYPE;
    }
    if (kind == UCAD_UNITS_APREC) {
        return UCAD_UNITS_MENU_APREC;
    }
    if (kind == UCAD_UNITS_INSUNITS) {
        return UCAD_UNITS_MENU_INS;
    }
    if (kind == UCAD_UNITS_BASE) {
        return UCAD_UNITS_MENU_BASE;
    }
    if (kind == UCAD_UNITS_LIGHTING) {
        return UCAD_UNITS_MENU_LIGHT;
    }
    return 0;
}

void ucad_units_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    float widest = ucad_text_width("359.9", value_scale);
    for (int menu = UCAD_UNITS_MENU_LTYPE; menu <= UCAD_UNITS_MENU_LIGHT; menu++) {
        int types = 1;
        int type0 = 0;
        if (menu == UCAD_UNITS_MENU_LPREC) {
            types = 5;
            type0 = 1;
        } else if (menu == UCAD_UNITS_MENU_APREC) {
            types = 5;
            type0 = 0;
        }
        int choices = ucad_units_choice_count(menu);
        for (int t = 0; t < types; t++) {
            for (int c = 0; c < choices; c++) {
                char label[64];
                ucad_units_choice_text(menu, type0 + t, c, label, sizeof label);
                float text_w = ucad_text_width(label, value_scale);
                if (text_w > widest) {
                    widest = text_w;
                }
            }
        }
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    float label_w = ucad_text_width("Custom Angle: ", text_scale);
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Drawing Units", text_scale);
    float section = card_x + pad + text_h + ucad_text_width("Insertion scale", text_scale);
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
    out->arrow = arrow;
    out->width = right - card_x;
}

void ucad_hatch_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    float widest = ucad_text_width("359.9", value_scale);
    static const int menus[] = {UCAD_HATCH_MENU_PATTERN, UCAD_HATCH_MENU_COLOR, UCAD_HATCH_MENU_ORDER};
    for (int m = 0; m < 3; m++) {
        int choices = ucad_hatch_choice_count(menus[m]);
        if (menus[m] == UCAD_HATCH_MENU_COLOR) {
            choices = 1;
        }
        for (int c = 0; c < choices; c++) {
            char label[96];
            ucad_hatch_choice_text(menus[m], c, label, sizeof label);
            float text_w = ucad_text_width(label, value_scale);
            if (text_w > widest) {
                widest = text_w;
            }
        }
    }
    char color_num[8];
    snprintf(color_num, sizeof color_num, "255");
    float color_w = ucad_text_width(color_num, value_scale) + value_h;
    if (color_w > widest) {
        widest = color_w;
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    static const char *row_labels[] = {"Pattern: ",     "Scale: ",           "Angle: ",
                                       "Alt color: ",   "Transparency: ",    "Associative: ",
                                       "Island detection: ", "Draw order: ", "Gap tolerance: "};
    float label_w = 0.0f;
    for (int i = 0; i < 9; i++) {
        float text_w = ucad_text_width(row_labels[i], text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Hatch/Fill", text_scale);
    float section = card_x + pad + text_h + ucad_text_width("Appearance", text_scale);
    float behavior = card_x + pad + text_h + ucad_text_width("Behavior", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    if (section + pad > right) {
        right = section + pad;
    }
    if (behavior + pad > right) {
        right = behavior + pad;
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
    out->arrow = arrow;
    out->width = right - card_x;
}

void ucad_layer_label(const char *name, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!name) {
        name = "";
    }
    int offsets[14];
    int points = 0;
    int i = 0;
    while (name[i] && points < 14) {
        offsets[points] = i;
        unsigned char lead = (unsigned char)name[i];
        int n = 1;
        if ((lead & 0x80) == 0) {
            n = 1;
        } else if ((lead & 0xE0) == 0xC0 && name[i + 1]) {
            n = 2;
        } else if ((lead & 0xF0) == 0xE0 && name[i + 1] && name[i + 2]) {
            n = 3;
        } else if ((lead & 0xF8) == 0xF0 && name[i + 1] && name[i + 2] && name[i + 3]) {
            n = 4;
        }
        i += n;
        points++;
    }
    if (points <= 13 && name[i] == 0) {
        snprintf(out, out_n, "%s", name);
        return;
    }
    int cut = offsets[13];
    if ((size_t)cut + 4 > out_n) {
        snprintf(out, out_n, "%s", name);
        return;
    }
    memcpy(out, name, (size_t)cut);
    memcpy(out + cut, "...", 4);
}

static float panel_content_width(const UcadShell *shell, const UcadDrawing *drawing, float scale)
{
    float text_scale = panel_text_scale(scale);
    float text_h = 8.0f * text_scale;
    float widest = 0.0f;
    if (shell) {
        for (int i = 0; i < shell->card_count; i++) {
            if (shell->cards[i] == UCAD_CARD_LAYERS) {
                UcadLayerBoxes boxes;
                ucad_layer_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_UNITS) {
                UcadUnitsBoxes boxes;
                ucad_units_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_HATCH) {
                UcadUnitsBoxes boxes;
                ucad_hatch_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_SETTINGS) {
                UcadUnitsBoxes boxes;
                ucad_settings_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_OSNAP) {
                UcadUnitsBoxes boxes;
                ucad_osnap_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_TEXT) {
                UcadUnitsBoxes boxes;
                ucad_text_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_LINE) {
                UcadUnitsBoxes boxes;
                ucad_line_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_DIM) {
                UcadUnitsBoxes boxes;
                ucad_dim_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] == UCAD_CARD_FILE) {
                UcadUnitsBoxes boxes;
                ucad_file_boxes(scale, 0.0f, &boxes);
                if (boxes.width > widest) {
                    widest = boxes.width;
                }
                continue;
            }
            if (shell->cards[i] != UCAD_CARD_STYLE) {
                continue;
            }
            PanelRows rows;
            style_rows(drawing, &rows);
            float value_scale = text_scale - scale / 6.0f;
            if (value_scale < 0.5f) {
                value_scale = 0.5f;
            }
            for (int r = 0; r < rows.count; r++) {
                float width = ucad_text_width(rows.name[r], text_scale);
                if (rows.value[r][0]) {
                    width += ucad_text_width(": ", text_scale);
                    width += ucad_text_width(rows.value[r], value_scale);
                }
                if (r > 0) {
                    width += text_h;
                }
                if (width > widest) {
                    widest = width;
                }
            }
        }
    }
    float close = text_h + 8.0f * scale;
    return widest + 16.0f * scale + close;
}

static void panel_limits(float window_w, float scale, float *min_w, float *max_w)
{
    float activity = snap(48.0f, scale);
    float mark = snap(22.0f, scale);
    float gap = ucad_chrome_gap(scale);
    /* Outer margins, the activity bar, and the splitter each keep their gap. */
    float max_width = window_w - activity - 4.0f * gap;
    if (max_width < 0.0f) {
        max_width = 0.0f;
    }
    if (mark > max_width) {
        mark = max_width;
    }
    *min_w = mark;
    *max_w = max_width;
}

float ucad_panel_width(const UcadShell *shell, const UcadDrawing *drawing, float width_px, float height_px,
                       float scale)
{
    (void)height_px;
    if (!shell || !shell->panel_open || shell->card_count <= 0) {
        return 0.0f;
    }
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float min_w = 0.0f;
    float max_w = 0.0f;
    panel_limits(width_px, scale, &min_w, &max_w);
    float fifth = width_px / 5.0f;
    float content = panel_content_width(shell, drawing, scale);
    float width = shell->panel_user ? shell->panel_width : (fifth > content ? fifth : content);
    if (width < min_w) {
        width = min_w;
    }
    if (width > max_w) {
        width = max_w;
    }
    return width;
}

static int card_rows(const UcadShell *shell, const UcadDrawing *drawing, int kind, PanelRows *rows)
{
    if (kind == UCAD_CARD_UNITS) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_units_row_count(shell ? shell->units_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_HATCH) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_hatch_row_count(shell ? shell->hatch_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_SETTINGS) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_settings_row_count(shell ? shell->settings_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_OSNAP) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_osnap_row_count();
        return rows->count;
    }
    if (kind == UCAD_CARD_TEXT) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_text_row_count(shell ? shell->text_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_LINE) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_line_row_count(shell ? shell->line_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_DIM) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_dim_row_count(shell ? shell->dims_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_FILE) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        rows->count = ucad_file_row_count(shell ? shell->file_open : 0);
        return rows->count;
    }
    if (kind == UCAD_CARD_LAYERS) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        int n = drawing && drawing->layer_count > 0 ? drawing->layer_count : 0;
        rows->count = 1 + n;
        return rows->count;
    }
    if (kind != UCAD_CARD_STYLE) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        return 0;
    }
    style_rows(drawing, rows);
    return rows->count;
}

static int palette_slot(int aci, int *col, int *row)
{
    if (aci >= 1 && aci <= 9) {
        *col = aci - 1;
        *row = 0;
        return 1;
    }
    if (aci >= 10 && aci <= 249) {
        int k = aci - 10;
        *col = k % 24;
        *row = 1 + k / 24;
        return 1;
    }
    if (aci >= 250 && aci <= 255) {
        *col = aci - 250;
        *row = 11;
        return 1;
    }
    return 0;
}

int ucad_palette_cell(const UcadPanelGeom *geom, int aci, float *x, float *y, float *s)
{
    if (!geom || geom->pal_kind != 1) {
        return 0;
    }
    int col = 0;
    int row = 0;
    if (!palette_slot(aci, &col, &row)) {
        return 0;
    }
    float step = geom->pal_cell + geom->pal_gap;
    if (x) {
        *x = geom->pal_grid_x + (float)col * step;
    }
    if (y) {
        *y = geom->pal_grid_y + (float)row * step;
    }
    if (s) {
        *s = geom->pal_cell;
    }
    return 1;
}

int ucad_palette_aci_at(const UcadPanelGeom *geom, float x, float y)
{
    if (!geom || geom->pal_kind != 1) {
        return 0;
    }
    float lx = x - geom->pal_grid_x;
    float ly = y - geom->pal_grid_y;
    if (lx < 0.0f || ly < 0.0f) {
        return 0;
    }
    float step = geom->pal_cell + geom->pal_gap;
    if (step <= 0.0f) {
        return 0;
    }
    int col = (int)(lx / step);
    int row = (int)(ly / step);
    float fx = lx - (float)col * step;
    float fy = ly - (float)row * step;
    if (fx >= geom->pal_cell || fy >= geom->pal_cell) {
        return 0;
    }
    if (row == 0) {
        return col >= 0 && col <= 8 ? col + 1 : 0;
    }
    if (row >= 1 && row <= 10) {
        if (col < 0 || col >= 24) {
            return 0;
        }
        int aci = 10 + (row - 1) * 24 + col;
        return aci <= 249 ? aci : 0;
    }
    if (row == 11 && col >= 0 && col <= 5) {
        return 250 + col;
    }
    return 0;
}

static void palette_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                          UcadPanelGeom *geom)
{
    geom->palette = 0;
    geom->pal_kind = 0;
    geom->pal_rows = 0;
    geom->pal_extra = 0;
    geom->pal_extra_h = 0.0f;
    if (!shell || !shell->palette_on || !layout) {
        return;
    }
    /* Line color keeps ByLayer and ByBlock above the swatches. Hatch keeps None.
       The layer grid has no extra rows, so its cells stay where they were. */
    int mode = shell->palette_on;
    int owner = UCAD_CARD_LAYERS;
    int extra = 0;
    int color_grid = mode == 1 || mode == 4 || mode == 5;
    if (mode == 4) {
        owner = UCAD_CARD_LINE;
        extra = 2;
    } else if (mode == 5) {
        owner = UCAD_CARD_HATCH;
        extra = 1;
    } else if (mode != 1 && mode != 2 && mode != 3) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == owner) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    float pad = 8.0f * scale;
    float header = geom->header > 0.0f ? geom->header : snap(22.0f, scale);
    const UcadCardGeom *owner_card = &geom->cards[card];
    float anchor_y = 0.0f;
    if (mode == 4 || mode == 5) {
        UcadUnitsBoxes boxes;
        int field = -1;
        if (mode == 4) {
            ucad_line_boxes(scale, owner_card->x, &boxes);
            int count = ucad_line_row_count(shell->line_open);
            for (int i = 0; i < count; i++) {
                if (ucad_line_row_kind(shell->line_open, i) == UCAD_LINE_COLOR) {
                    field = i;
                    break;
                }
            }
        } else {
            ucad_hatch_boxes(scale, owner_card->x, &boxes);
            int count = ucad_hatch_row_count(shell->hatch_open);
            for (int i = 0; i < count; i++) {
                if (ucad_hatch_row_kind(shell->hatch_open, i) == UCAD_HATCH_COLOR) {
                    field = i;
                    break;
                }
            }
        }
        if (field < 0 || boxes.row_h <= 0.0f) {
            return;
        }
        anchor_y = owner_card->y + boxes.pad + (float)field * boxes.row_h;
    } else {
        UcadLayerBoxes boxes;
        ucad_layer_boxes(scale, owner_card->x, &boxes);
        int index = shell->palette_layer;
        if (index < 0) {
            index = 0;
        }
        anchor_y = owner_card->y + boxes.pad + (float)(index + 1) * boxes.row_h;
    }
    float cell = 0.0f;
    float gap = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float extra_h = 0.0f;
    int rows = 0;
    if (!color_grid) {
        int layer = shell->palette_layer;
        rows = mode == 2 ? ucad_ltype_choice_count(drawing) : ucad_lineweight_choice_count(drawing, layer);
        float text_scale = panel_text_scale(scale);
        float row_h = 8.0f * text_scale + 4.0f * scale;
        float widest = ucad_text_width(mode == 2 ? "Continuous" : "2.11 mm", text_scale);
        for (int i = 0; i < rows; i++) {
            char label[256];
            if (mode == 2) {
                ucad_ltype_choice_text(drawing, i, label, sizeof label);
            } else {
                ucad_lineweight_choice_text(drawing, layer, i, label, sizeof label);
            }
            float text_w = ucad_text_width(label, text_scale);
            if (text_w > widest) {
                widest = text_w;
            }
        }
        float cap = 280.0f * scale;
        if (widest > cap) {
            widest = cap;
        }
        cell = row_h;
        width = pad * 2.0f + widest + 16.0f * scale;
        height = header + pad + (float)rows * row_h + pad;
    } else {
        cell = snap(11.0f, scale);
        if (cell < 8.0f) {
            cell = 8.0f;
        }
        gap = snap(3.0f, scale);
        if (gap < 2.0f) {
            gap = 2.0f;
        }
        width = pad * 2.0f + 24.0f * cell + 23.0f * gap;
        height = header + pad + 12.0f * cell + 11.0f * gap + pad;
        if (extra > 0) {
            extra_h = 8.0f * panel_text_scale(scale) + 4.0f * scale;
            height += (float)extra * extra_h;
        }
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_w = layout->status.x + layout->status.w + window_gap;
    float window_h = layout->status.y + layout->status.h + window_gap;
    if (!color_grid && cell > 0.0f) {
        float max_h = window_h - 2.0f * window_gap;
        if (height > max_h) {
            float room = max_h - header - pad - pad;
            rows = room > cell ? (int)(room / cell) : 1;
            if (rows < 1) {
                rows = 1;
            }
            height = header + pad + (float)rows * cell + pad;
        }
    }
    float x = owner_card->x - window_gap - width;
    if (x < window_gap) {
        x = window_gap;
    }
    if (x + width > window_w - window_gap) {
        x = window_w - window_gap - width;
    }
    if (x < 0.0f) {
        x = 0.0f;
    }
    float y = anchor_y;
    if (y + height > window_h - window_gap) {
        y = window_h - window_gap - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->palette = 1;
    geom->pal_kind = color_grid ? 1 : mode;
    geom->pal_rows = rows;
    geom->pal_extra = extra;
    geom->pal_extra_h = extra > 0 ? extra_h : 0.0f;
    geom->pal_x = x;
    geom->pal_y = y;
    geom->pal_w = width;
    geom->pal_h = height;
    geom->pal_cell = cell;
    geom->pal_gap = gap;
    geom->pal_header = header;
    geom->pal_grid_x = x + pad;
    geom->pal_grid_y = y + header + pad + (extra > 0 ? (float)extra * extra_h : 0.0f);
}

static int units_menu_section(int menu)
{
    if (menu == UCAD_UNITS_MENU_LTYPE || menu == UCAD_UNITS_MENU_LPREC) {
        return UCAD_UNITS_OPEN_LENGTH;
    }
    if (menu == UCAD_UNITS_MENU_ATYPE || menu == UCAD_UNITS_MENU_APREC) {
        return UCAD_UNITS_OPEN_ANGLE;
    }
    if (menu == UCAD_UNITS_MENU_INS) {
        return UCAD_UNITS_OPEN_INSERT;
    }
    if (menu == UCAD_UNITS_MENU_BASE) {
        return UCAD_UNITS_OPEN_DIR;
    }
    if (menu == UCAD_UNITS_MENU_LIGHT) {
        return UCAD_UNITS_OPEN_LIGHT;
    }
    return 0;
}

static void units_menu_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                             UcadPanelGeom *geom)
{
    geom->units_menu = 0;
    geom->menu_rows = 0;
    geom->menu_first = 0;
    if (!shell || !shell->units_menu || !layout) {
        return;
    }
    int section = units_menu_section(shell->units_menu);
    if (section && !(shell->units_open & section)) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_UNITS) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *units = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_units_boxes(scale, units->x, &boxes);
    int field = -1;
    int rows = ucad_units_row_count(shell->units_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_units_menu_for(ucad_units_row_kind(shell->units_open, i)) == shell->units_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_units_choice_count(shell->units_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->units_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = units->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = units->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
    (void)drawing;
}

static int hatch_menu_section(int menu)
{
    if (menu == UCAD_HATCH_MENU_PATTERN || menu == UCAD_HATCH_MENU_COLOR) {
        return UCAD_HATCH_OPEN_APPEAR;
    }
    if (menu == UCAD_HATCH_MENU_ORDER) {
        return UCAD_HATCH_OPEN_BEHAVE;
    }
    return 0;
}

static void hatch_menu_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                             UcadPanelGeom *geom)
{
    if (!shell || !shell->hatch_menu || !layout || shell->hatch_menu == UCAD_HATCH_MENU_COLOR) {
        return;
    }
    int section = hatch_menu_section(shell->hatch_menu);
    if (section && !(shell->hatch_open & section)) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_HATCH) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *hatch = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_hatch_boxes(scale, hatch->x, &boxes);
    int field = -1;
    int rows = ucad_hatch_row_count(shell->hatch_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_hatch_menu_for(ucad_hatch_row_kind(shell->hatch_open, i)) == shell->hatch_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_hatch_choice_count(shell->hatch_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->hatch_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = hatch->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = hatch->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
    (void)drawing;
}

static int text_menu_section(int menu)
{
    if (menu == UCAD_TEXT_MENU_STYLE || menu == UCAD_TEXT_MENU_JUST) {
        return UCAD_TEXT_OPEN_APPEAR;
    }
    return 0;
}

static void text_menu_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                            UcadPanelGeom *geom)
{
    if (!shell || !shell->text_menu || !layout) {
        return;
    }
    int section = text_menu_section(shell->text_menu);
    if (section && !(shell->text_open & section)) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_TEXT) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *text_card = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_text_boxes(scale, text_card->x, &boxes);
    int field = -1;
    int rows = ucad_text_row_count(shell->text_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_text_menu_for(ucad_text_row_kind(shell->text_open, i)) == shell->text_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_text_choice_count(drawing, shell->text_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->text_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = text_card->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = text_card->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
}

static int line_menu_section(int menu)
{
    if (menu == UCAD_LINE_MENU_COLOR || menu == UCAD_LINE_MENU_LTYPE || menu == UCAD_LINE_MENU_WEIGHT) {
        return UCAD_LINE_OPEN_APPEAR;
    }
    return 0;
}

static void line_menu_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                            UcadPanelGeom *geom)
{
    if (!shell || !shell->line_menu || !layout || shell->line_menu == UCAD_LINE_MENU_COLOR) {
        return;
    }
    int section = line_menu_section(shell->line_menu);
    if (section && !(shell->line_open & section)) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_LINE) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *line_card = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_line_boxes(scale, line_card->x, &boxes);
    int field = -1;
    int rows = ucad_line_row_count(shell->line_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_line_menu_for(ucad_line_row_kind(shell->line_open, i)) == shell->line_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_line_choice_count(drawing, shell->line_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->line_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = line_card->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = line_card->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
}

static int dims_menu_section(int menu)
{
    if (menu == UCAD_DIM_MENU_UNITS) {
        return UCAD_DIM_OPEN_APPEAR;
    }
    if (menu == UCAD_DIM_MENU_LAYER) {
        return UCAD_DIM_OPEN_LAYER;
    }
    return 0;
}

static void dims_menu_place(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                            UcadPanelGeom *geom)
{
    if (!shell || !shell->dims_menu || !layout) {
        return;
    }
    int section = dims_menu_section(shell->dims_menu);
    if (section && !(shell->dims_open & section)) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_DIM) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *dim_card = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_dim_boxes(scale, dim_card->x, &boxes);
    int field = -1;
    int rows = ucad_dim_row_count(shell->dims_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_dim_menu_for(ucad_dim_row_kind(shell->dims_open, i)) == shell->dims_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_dim_choice_count(drawing, shell->dims_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->dims_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = dim_card->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = dim_card->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
}

static void file_menu_place(const UcadShell *shell, const UcadLayout *layout, UcadPanelGeom *geom)
{
    if (!shell || !shell->file_menu || !layout) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_FILE) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    const UcadCardGeom *file_card = &geom->cards[card];
    UcadUnitsBoxes boxes;
    ucad_file_boxes(scale, file_card->x, &boxes);
    int field = -1;
    int rows = ucad_file_row_count(shell->file_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_file_menu_for(ucad_file_row_kind(shell->file_open, i)) == shell->file_menu) {
            field = i;
            break;
        }
    }
    if (field < 0 || boxes.row_h <= 0.0f) {
        return;
    }
    int count = ucad_file_choice_count(shell, shell->file_menu);
    if (count <= 0) {
        return;
    }
    float window_gap = ucad_chrome_gap(scale);
    float window_h = layout->status.y + layout->status.h + window_gap;
    float pad = 4.0f * scale;
    float max_h = window_h - 2.0f * window_gap;
    int visible = count;
    if (boxes.row_h > 0.0f) {
        float room = max_h - pad - pad;
        int fit = room > boxes.row_h ? (int)(room / boxes.row_h) : 1;
        if (fit < 1) {
            fit = 1;
        }
        if (visible > fit) {
            visible = fit;
        }
    }
    int first = shell->file_scroll;
    if (first < 0) {
        first = 0;
    }
    if (first > count - visible) {
        first = count - visible;
    }
    if (first < 0) {
        first = 0;
    }
    float height = pad + (float)visible * boxes.row_h + pad;
    float y = file_card->y + boxes.pad + (float)(field + 1) * boxes.row_h;
    if (y + height > window_h - window_gap) {
        y = file_card->y + boxes.pad + (float)field * boxes.row_h - height;
    }
    if (y < window_gap) {
        y = window_gap;
    }
    geom->units_menu = 1;
    geom->menu_x = boxes.box_x;
    geom->menu_y = y;
    geom->menu_w = boxes.box_w;
    geom->menu_h = height;
    geom->menu_row_h = boxes.row_h;
    geom->menu_rows = visible;
    geom->menu_first = first;
    geom->menu_list_y = y + pad;
}

void ucad_panel_geometry(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                         UcadPanelGeom *out)
{
    memset(out, 0, sizeof *out);
    if (!shell || !layout || !shell->panel_open || layout->panel.w <= 0.0f || shell->card_count <= 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    float text_scale = panel_text_scale(scale);
    float text_h = 8.0f * text_scale;
    float row_h = text_h + 4.0f * scale;
    float pad = 8.0f * scale;
    out->open = 1;
    out->x = layout->panel.x;
    out->y = layout->panel.y;
    out->w = layout->panel.w;
    out->h = layout->panel.h;
    out->header = layout->status.h;
    out->body = out->y + out->header + ucad_chrome_gap(scale);
    if (out->body > out->y + out->h) {
        out->body = out->y + out->h;
    }
    out->scroll = shell->panel_scroll;
    if (out->scroll < 0.0f) {
        out->scroll = 0.0f;
    }
    float content = 0.0f;
    int n = shell->card_count;
    if (n > UCAD_PANEL_CARDS) {
        n = UCAD_PANEL_CARDS;
    }
    float heights[UCAD_PANEL_CARDS];
    for (int i = 0; i < n; i++) {
        PanelRows rows;
        int count = card_rows(shell, drawing, shell->cards[i], &rows);
        float height = pad + (float)count * row_h + pad;
        if (height < out->header) {
            height = out->header;
        }
        heights[i] = height;
        content += height;
    }
    out->content_h = content;
    float view_h = out->y + out->h - out->body;
    if (view_h < 0.0f) {
        view_h = 0.0f;
    }
    out->gutter = content > view_h + 0.5f ? snap(10.0f, scale) : 0.0f;
    if (out->gutter > out->w) {
        out->gutter = out->w;
    }
    float body_w = out->w - out->gutter;
    float y = out->body - out->scroll;
    out->ncard = n;
    for (int i = 0; i < n; i++) {
        UcadCardGeom *card = &out->cards[i];
        PanelRows rows;
        card_rows(shell, drawing, shell->cards[i], &rows);
        card->kind = shell->cards[i];
        card->x = out->x;
        card->y = y;
        card->w = body_w;
        card->h = heights[i];
        float hit = text_h + 8.0f * scale;
        if (hit > card->h) {
            hit = card->h;
        }
        card->close_w = hit;
        card->close_h = hit;
        card->close_x = card->x + card->w - hit;
        card->close_y = card->y;
        if (rows.weight_row >= 0) {
            card->row_x = card->x;
            card->row_y = card->y + pad + (float)rows.weight_row * row_h;
            card->row_w = card->w;
            card->row_h = row_h;
        }
        y += card->h;
    }
    float mark = out->header > 0.0f ? out->header : snap(22.0f, scale);
    out->close_w = mark;
    out->close_h = mark;
    out->close_x = out->x + out->w - mark;
    out->close_y = out->y;
    palette_place(shell, layout, drawing, out);
    units_menu_place(shell, layout, drawing, out);
    hatch_menu_place(shell, layout, drawing, out);
    text_menu_place(shell, layout, drawing, out);
    line_menu_place(shell, layout, drawing, out);
    dims_menu_place(shell, layout, drawing, out);
    file_menu_place(shell, layout, out);
}

static int point_in(float x, float y, float rx, float ry, float rw, float rh)
{
    return rw > 0.0f && rh > 0.0f && x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

int ucad_split_metrics(const UcadLayout *layout, float *cx, float *cy, float *radius, float *spacing)
{
    if (!layout || layout->panel.w <= 0.0f || layout->panel.h <= 0.0f) {
        return 0;
    }
    float left = layout->viewport.x + layout->viewport.w;
    float right = layout->panel.x;
    float gutter = right - left;
    if (gutter < 2.0f) {
        return 0;
    }
    float r = gutter * 0.18f;
    if (r < 1.0f) {
        r = 1.0f;
    }
    if (r * 2.0f > gutter - 1.0f) {
        r = (gutter - 1.0f) * 0.5f;
    }
    if (r < 0.6f) {
        r = 0.6f;
    }
    float space = r * 3.2f;
    float limit = layout->panel.h * 0.45f;
    if (space + r > limit && limit > r) {
        space = limit - r;
    }
    if (cx) {
        *cx = (left + right) * 0.5f;
    }
    if (cy) {
        *cy = layout->panel.y + layout->panel.h * 0.5f;
    }
    if (radius) {
        *radius = r;
    }
    if (spacing) {
        *spacing = space;
    }
    return 1;
}

int ucad_split_hit(const UcadLayout *layout, float x, float y)
{
    float cx = 0.0f;
    float cy = 0.0f;
    float r = 0.0f;
    float space = 0.0f;
    if (!ucad_split_metrics(layout, &cx, &cy, &r, &space)) {
        return 0;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    float pad = roundf(6.0f * scale);
    if (pad < 4.0f) {
        pad = 4.0f;
    }
    float half_w = r + pad;
    float half_h = space + r + pad;
    return x >= cx - half_w && x < cx + half_w && y >= cy - half_h && y < cy + half_h;
}

int ucad_panel_hit(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, float x,
                   float y, UcadPanelHit *hit)
{
    if (hit) {
        hit->action = UCAD_PANEL_NONE;
        hit->card = -1;
        hit->row = -1;
        hit->part = 0;
        hit->value = 0;
    }
    if (ucad_split_hit(layout, x, y)) {
        if (hit) {
            hit->action = UCAD_PANEL_DRAG;
        }
        return 1;
    }
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    if (geom.units_menu && hit) {
        if (point_in(x, y, geom.menu_x, geom.menu_y, geom.menu_w, geom.menu_h)) {
            float ly = y - geom.menu_list_y;
            int row = geom.menu_row_h > 0.0f ? (int)(ly / geom.menu_row_h) : -1;
            int file_list = shell && shell->file_menu;
            int dims_list = shell && shell->dims_menu && !file_list;
            int line_list = shell && shell->line_menu && !dims_list && !file_list;
            int text_list = shell && shell->text_menu && !line_list && !dims_list && !file_list;
            int hatch_list = shell && shell->hatch_menu && !text_list && !line_list && !dims_list && !file_list;
            if (file_list) {
                hit->action = UCAD_PANEL_FILE;
            } else if (dims_list) {
                hit->action = UCAD_PANEL_DIM;
            } else if (line_list) {
                hit->action = UCAD_PANEL_LINE;
            } else if (text_list) {
                hit->action = UCAD_PANEL_TEXT;
            } else if (hatch_list) {
                hit->action = UCAD_PANEL_HATCH;
            } else {
                hit->action = UCAD_PANEL_UNITS;
            }
            if (ly >= 0.0f && row >= 0 && row < geom.menu_rows && x >= geom.menu_x &&
                x < geom.menu_x + geom.menu_w) {
                if (file_list) {
                    hit->part = UCAD_FILE_CHOICE;
                } else if (dims_list) {
                    hit->part = UCAD_DIM_CHOICE;
                } else if (line_list) {
                    hit->part = UCAD_LINE_CHOICE;
                } else if (text_list) {
                    hit->part = UCAD_TEXT_CHOICE;
                } else if (hatch_list) {
                    hit->part = UCAD_HATCH_CHOICE;
                } else {
                    hit->part = UCAD_UNITS_CHOICE;
                }
                hit->value = geom.menu_first + row;
            }
            return 1;
        }
    }
    if (geom.palette && hit) {
        if (geom.pal_kind == 1) {
            if (shell && geom.pal_extra > 0 && geom.pal_extra_h > 0.0f) {
                float top = geom.pal_grid_y - (float)geom.pal_extra * geom.pal_extra_h;
                if (x >= geom.pal_x && x < geom.pal_x + geom.pal_w && y >= top && y < geom.pal_grid_y) {
                    int row = (int)((y - top) / geom.pal_extra_h);
                    if (row >= 0 && row < geom.pal_extra) {
                        hit->card = -1;
                        if (shell->palette_on == 4) {
                            hit->action = UCAD_PANEL_LINE;
                            hit->part = UCAD_LINE_CHOICE;
                            hit->value = row;
                            return 1;
                        }
                        if (shell->palette_on == 5) {
                            hit->action = UCAD_PANEL_HATCH;
                            hit->part = UCAD_HATCH_CHOICE;
                            hit->value = row;
                            return 1;
                        }
                    }
                }
            }
            int aci = ucad_palette_aci_at(&geom, x, y);
            if (aci > 0) {
                if (shell && shell->palette_on == 4) {
                    hit->action = UCAD_PANEL_LINE;
                    hit->card = -1;
                    hit->part = UCAD_LINE_CHOICE;
                    hit->value = aci + 1;
                    return 1;
                }
                if (shell && shell->palette_on == 5) {
                    hit->action = UCAD_PANEL_HATCH;
                    hit->card = -1;
                    hit->part = UCAD_HATCH_CHOICE;
                    hit->value = aci;
                    return 1;
                }
                hit->action = UCAD_PANEL_LAYER;
                hit->part = UCAD_LAYER_SWATCH;
                hit->value = aci;
                hit->row = shell->palette_layer;
                return 1;
            }
        } else if (geom.pal_cell > 0.0f && x >= geom.pal_grid_x && x < geom.pal_x + geom.pal_w - 8.0f) {
            float ly = y - geom.pal_grid_y;
            int row = (int)(ly / geom.pal_cell);
            if (ly >= 0.0f && row >= 0 && row < geom.pal_rows) {
                hit->action = UCAD_PANEL_LAYER;
                hit->part = UCAD_LAYER_CHOICE;
                hit->value = row;
                hit->row = shell->palette_layer;
                return 1;
            }
        }
        float mark = geom.pal_header;
        if (point_in(x, y, geom.pal_x + geom.pal_w - mark, geom.pal_y, mark, mark)) {
            hit->action = UCAD_PANEL_LAYER;
            hit->part = UCAD_LAYER_DISMISS;
            return 1;
        }
        if (point_in(x, y, geom.pal_x, geom.pal_y, geom.pal_w, geom.pal_h)) {
            hit->action = UCAD_PANEL_LAYER;
            return 1;
        }
        if (point_in(x, y, geom.x, geom.y, geom.w, geom.h)) {
            hit->action = UCAD_PANEL_LAYER;
            hit->part = UCAD_LAYER_DISMISS;
            return 1;
        }
    }
    if (!geom.open || !point_in(x, y, geom.x, geom.y, geom.w, geom.h)) {
        return 0;
    }
    if (!hit) {
        return 1;
    }
    if (point_in(x, y, geom.close_x, geom.close_y, geom.close_w, geom.close_h)) {
        hit->action = UCAD_PANEL_COLLAPSE;
        return 1;
    }
    float view_top = geom.body;
    float view_bot = geom.y + geom.h;
    for (int i = 0; i < geom.ncard; i++) {
        const UcadCardGeom *card = &geom.cards[i];
        if (card->y + card->h <= view_top || card->y >= view_bot) {
            continue;
        }
        if (point_in(x, y, card->close_x, card->close_y, card->close_w, card->close_h) &&
            card->close_y + card->close_h > view_top && card->close_y < view_bot) {
            hit->action = UCAD_PANEL_CLOSE;
            hit->card = i;
            return 1;
        }
        if (card->kind == UCAD_CARD_STYLE &&
            point_in(x, y, card->row_x, card->row_y, card->row_w, card->row_h) &&
            card->row_y + card->row_h > view_top && card->row_y < view_bot) {
            hit->action = UCAD_PANEL_LINEWEIGHT;
            hit->card = i;
            return 1;
        }
        if (card->kind == UCAD_CARD_LAYERS) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadLayerBoxes boxes;
            ucad_layer_boxes(scale, card->x, &boxes);
            float title_y = card->y + boxes.pad;
            int title_shown = title_y + boxes.row_h > view_top && title_y < view_bot && x >= card->x &&
                              x < card->x + card->w;
            if (title_shown && boxes.add_x + boxes.add_w <= card->close_x &&
                point_in(x, y, boxes.add_x, title_y, boxes.add_w, boxes.row_h)) {
                hit->action = UCAD_PANEL_LAYER;
                hit->card = i;
                hit->part = UCAD_LAYER_ADD;
                return 1;
            }
            if (title_shown && boxes.remove_x + boxes.remove_w <= card->close_x &&
                point_in(x, y, boxes.remove_x, title_y, boxes.remove_w, boxes.row_h)) {
                int row = shell->layer_row;
                if (!drawing || row < 0 || row >= drawing->layer_count) {
                    row = 0;
                }
                hit->action = UCAD_PANEL_LAYER;
                hit->card = i;
                hit->row = row;
                hit->part = UCAD_LAYER_REMOVE;
                return 1;
            }
            if (drawing && drawing->layer_count > 0) {
                float row0 = card->y + boxes.pad + boxes.row_h;
                if (y >= row0 && y < card->y + card->h && boxes.row_h > 0.0f) {
                    int index = (int)((y - row0) / boxes.row_h);
                    if (index >= 0 && index < drawing->layer_count) {
                        float ry = row0 + (float)index * boxes.row_h;
                        if (ry + boxes.row_h > view_top && ry < view_bot && x >= card->x && x < card->x + card->w) {
                            hit->action = UCAD_PANEL_LAYER;
                            hit->card = i;
                            hit->row = index;
                            if (point_in(x, y, boxes.bulb_x, ry, boxes.bulb_w, boxes.row_h)) {
                                hit->part = UCAD_LAYER_BULB;
                            } else if (point_in(x, y, boxes.swatch_x, ry,
                                                boxes.hex_x + boxes.hex_w - boxes.swatch_x, boxes.row_h)) {
                                hit->part = UCAD_LAYER_COLOR;
                            } else if (point_in(x, y, boxes.ltype_x, ry, boxes.ltype_w, boxes.row_h)) {
                                hit->part = UCAD_LAYER_LTYPE;
                            } else if (point_in(x, y, boxes.weight_x, ry, boxes.weight_w, boxes.row_h)) {
                                hit->part = UCAD_LAYER_LWEIGHT;
                            } else if (point_in(x, y, boxes.active_x, ry, boxes.active_w, boxes.row_h)) {
                                hit->part = UCAD_LAYER_ACTIVE;
                            } else if (point_in(x, y, boxes.name_x, ry, boxes.name_w, boxes.row_h)) {
                                hit->part = UCAD_LAYER_NAME;
                            } else {
                                hit->part = UCAD_LAYER_PICK;
                            }
                            return 1;
                        }
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_UNITS && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_units_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_units_row_count(shell->units_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_units_row_kind(shell->units_open, index);
                        hit->action = UCAD_PANEL_UNITS;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_UNITS_LTYPE || kind == UCAD_UNITS_LPREC || kind == UCAD_UNITS_ATYPE ||
                                    kind == UCAD_UNITS_APREC || kind == UCAD_UNITS_INSUNITS || kind == UCAD_UNITS_BASE ||
                                    kind == UCAD_UNITS_CUSTOM || kind == UCAD_UNITS_LIGHTING;
                        if (kind >= UCAD_UNITS_LENGTH && kind <= UCAD_UNITS_LIGHT) {
                            hit->part = kind;
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_HATCH && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_hatch_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_hatch_row_count(shell->hatch_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_hatch_row_kind(shell->hatch_open, index);
                        hit->action = UCAD_PANEL_HATCH;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_HATCH_PATTERN || kind == UCAD_HATCH_SCALE || kind == UCAD_HATCH_ANGLE ||
                                    kind == UCAD_HATCH_COLOR || kind == UCAD_HATCH_TRANS || kind == UCAD_HATCH_ASSOC ||
                                    kind == UCAD_HATCH_ISLAND || kind == UCAD_HATCH_ORDER || kind == UCAD_HATCH_GAP;
                        if (kind == UCAD_HATCH_APPEAR || kind == UCAD_HATCH_BEHAVE) {
                            hit->part = kind;
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_SETTINGS && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_settings_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_settings_row_count(shell->settings_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_settings_row_kind(shell->settings_open, index);
                        hit->action = UCAD_PANEL_SETTINGS;
                        hit->card = i;
                        hit->row = index;
                        if (kind == UCAD_SETTINGS_APPEAR) {
                            hit->part = kind;
                        } else if (kind == UCAD_SETTINGS_GRID || kind == UCAD_SETTINGS_MENU) {
                            float box_y = ry + boxes.text_h - boxes.value_h - 2.0f * scale;
                            if (box_y < ry) {
                                box_y = ry;
                            }
                            int current = kind == UCAD_SETTINGS_GRID ? shell->grid_intensity : shell->menu_opacity;
                            UcadSliderGeom slider;
                            ucad_slider_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, scale, boxes.value_scale,
                                             current, kind == UCAD_SETTINGS_MENU, &slider);
                            if (x >= slider.x && x < slider.x + slider.w) {
                                hit->part = kind;
                                hit->value = ucad_slider_value_at(&slider, x);
                            }
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_OSNAP && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_osnap_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_osnap_row_count();
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_osnap_row_kind(index);
                        hit->action = UCAD_PANEL_OSNAP;
                        hit->card = i;
                        hit->row = index;
                        if (kind != 0) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_TEXT && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_text_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_text_row_count(shell->text_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_text_row_kind(shell->text_open, index);
                        hit->action = UCAD_PANEL_TEXT;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_TEXT_STYLE || kind == UCAD_TEXT_HEIGHT || kind == UCAD_TEXT_ROT ||
                                    kind == UCAD_TEXT_JUST || kind == UCAD_TEXT_WIDTH;
                        if (kind == UCAD_TEXT_APPEAR || kind == UCAD_TEXT_MULTI) {
                            hit->part = kind;
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_LINE && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_line_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_line_row_count(shell->line_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_line_row_kind(shell->line_open, index);
                        hit->action = UCAD_PANEL_LINE;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_LINE_COLOR || kind == UCAD_LINE_LTYPE || kind == UCAD_LINE_WEIGHT ||
                                    kind == UCAD_LINE_LTSCALE;
                        if (kind == UCAD_LINE_APPEAR || kind == UCAD_LINE_SCALE) {
                            hit->part = kind;
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_DIM && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_dim_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_dim_row_count(shell->dims_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_dim_row_kind(shell->dims_open, index);
                        hit->action = UCAD_PANEL_DIM;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_DIM_HEIGHT || kind == UCAD_DIM_ARROW || kind == UCAD_DIM_EXO ||
                                    kind == UCAD_DIM_UNITS || kind == UCAD_DIM_DIMLAYER;
                        if (kind == UCAD_DIM_APPEAR || kind == UCAD_DIM_LAYER) {
                            hit->part = kind;
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
        if (card->kind == UCAD_CARD_FILE && shell) {
            float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
            UcadUnitsBoxes boxes;
            ucad_file_boxes(scale, card->x, &boxes);
            if (boxes.row_h > 0.0f && y >= card->y + boxes.pad && x >= card->x && x < card->x + card->w) {
                int index = (int)((y - (card->y + boxes.pad)) / boxes.row_h);
                int count = ucad_file_row_count(shell->file_open);
                if (index >= 0 && index < count) {
                    float ry = card->y + boxes.pad + (float)index * boxes.row_h;
                    if (ry + boxes.row_h > view_top && ry < view_bot) {
                        int kind = ucad_file_row_kind(shell->file_open, index);
                        hit->action = UCAD_PANEL_FILE;
                        hit->card = i;
                        hit->row = index;
                        int field = kind == UCAD_FILE_OPEN || kind == UCAD_FILE_SAVE || kind == UCAD_FILE_FORMAT ||
                                    kind == UCAD_FILE_TAGS;
                        if (kind == UCAD_FILE_PROJECT || kind == UCAD_FILE_FILE) {
                            hit->part = kind;
                        } else if (kind == UCAD_FILE_OPEN_BROWSE || kind == UCAD_FILE_SAVE_BROWSE) {
                            float bx = 0.0f;
                            float by = 0.0f;
                            float bw = 0.0f;
                            float bh = 0.0f;
                            ucad_file_browse_rect(&boxes, ry, scale, &bx, &by, &bw, &bh);
                            if (point_in(x, y, bx, by, bw, bh)) {
                                hit->part = kind;
                            }
                        } else if (field && point_in(x, y, boxes.box_x, ry, boxes.box_w, boxes.row_h)) {
                            hit->part = kind;
                        }
                        return 1;
                    }
                }
            }
        }
    }
    return 1;
}

void ucad_shell_show_style(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_STYLE) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_STYLE;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
}

void ucad_shell_show_layers(UcadShell *shell, const UcadDrawing *drawing)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_LAYERS) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_LAYERS;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->layer_edit = 0;
    shell->palette_on = 0;
    int row = 0;
    if (drawing && drawing->current_layer >= 0 && drawing->layer_count > 0 &&
        drawing->current_layer < drawing->layer_count) {
        row = drawing->current_layer;
    }
    shell->layer_row = row;
}

void ucad_shell_show_units(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_UNITS) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_UNITS;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->units_menu = 0;
    shell->units_edit = 0;
    shell->units_scroll = 0;
}

void ucad_shell_show_hatch(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_HATCH) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_HATCH;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->hatch_menu = 0;
    shell->hatch_edit = 0;
    shell->hatch_scroll = 0;
}

void ucad_shell_show_text(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_TEXT) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_TEXT;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->text_menu = 0;
    shell->text_edit = 0;
    shell->text_scroll = 0;
}

void ucad_shell_show_line(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_LINE) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_LINE;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->line_menu = 0;
    shell->line_edit = 0;
    shell->line_scroll = 0;
}

void ucad_shell_show_dim(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_DIM) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_DIM;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->dims_menu = 0;
    shell->dims_edit = 0;
    shell->dims_scroll = 0;
}

static void set_file_text(char *text, size_t cap, int *len, int *caret, const char *value)
{
    snprintf(text, cap, "%s", value ? value : "");
    *len = (int)strlen(text);
    *caret = *len;
}

static void fill_file_fields(UcadShell *shell, const UcadDrawing *drawing, int focus_save)
{
    shell->file_open |= UCAD_FILE_OPEN_FILE;
    shell->file_menu = 0;
    shell->file_phase = 0;
    shell->file_press = 0;
    shell->file_binary = drawing && drawing->dxf_binary ? 1 : 0;
    if (focus_save) {
        const char *path = drawing && drawing->path[0] ? drawing->path : "";
        set_file_text(shell->file_save_text, sizeof shell->file_save_text, &shell->file_save_len,
                      &shell->file_save_caret, path);
        shell->file_edit = UCAD_FILE_SAVE;
    } else {
        shell->file_open_text[0] = 0;
        shell->file_open_len = 0;
        shell->file_open_caret = 0;
        shell->file_edit = UCAD_FILE_OPEN;
        if (!shell->file_save_text[0] && drawing && drawing->path[0]) {
            set_file_text(shell->file_save_text, sizeof shell->file_save_text, &shell->file_save_len,
                          &shell->file_save_caret, drawing->path);
        }
    }
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

void ucad_shell_show_file(UcadShell *shell, const UcadDrawing *drawing, int focus_save)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_FILE) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            fill_file_fields(shell, drawing, focus_save);
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_FILE;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
    shell->file_scroll = 0;
    fill_file_fields(shell, drawing, focus_save);
}

static const struct {
    int kind;
    const char *title;
} k_card_menu[] = {
    {UCAD_CARD_STYLE, "Style"},
    {UCAD_CARD_LAYERS, "Layers"},
    {UCAD_CARD_UNITS, "Drawing Units"},
    {UCAD_CARD_HATCH, "Hatch/Fill"},
    {UCAD_CARD_SETTINGS, "Global settings"},
    {UCAD_CARD_OSNAP, "Object Snaps"},
    {UCAD_CARD_TEXT, "Text"},
    {UCAD_CARD_LINE, "Line"},
    {UCAD_CARD_DIM, "Dimensions"},
    {UCAD_CARD_FILE, "Open/Save"},
};

int ucad_card_menu_count(void)
{
    return (int)(sizeof k_card_menu / sizeof k_card_menu[0]);
}

int ucad_card_menu_kind(int index)
{
    if (index < 0 || index >= ucad_card_menu_count()) {
        return 0;
    }
    return k_card_menu[index].kind;
}

const char *ucad_card_menu_title(int index)
{
    if (index < 0 || index >= ucad_card_menu_count()) {
        return "";
    }
    return k_card_menu[index].title;
}

int ucad_shell_card_shown(const UcadShell *shell, int kind)
{
    if (!shell) {
        return 0;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == kind) {
            return 1;
        }
    }
    return 0;
}

void ucad_shell_toggle_card(UcadShell *shell, UcadDrawing *drawing, int kind)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == kind) {
            ucad_panel_close_card(shell, i);
            return;
        }
    }
    switch (kind) {
    case UCAD_CARD_STYLE:
        ucad_shell_show_style(shell);
        break;
    case UCAD_CARD_LAYERS:
        ucad_shell_show_layers(shell, drawing);
        break;
    case UCAD_CARD_UNITS:
        ucad_shell_show_units(shell);
        break;
    case UCAD_CARD_HATCH:
        ucad_shell_show_hatch(shell);
        break;
    case UCAD_CARD_SETTINGS:
        ucad_shell_show_settings(shell);
        break;
    case UCAD_CARD_OSNAP:
        ucad_shell_show_osnap(shell);
        break;
    case UCAD_CARD_TEXT:
        ucad_shell_show_text(shell);
        break;
    case UCAD_CARD_LINE:
        ucad_shell_show_line(shell);
        break;
    case UCAD_CARD_DIM:
        ucad_shell_show_dim(shell);
        break;
    case UCAD_CARD_FILE:
        ucad_shell_show_file(shell, drawing, 0);
        break;
    default:
        break;
    }
}

static const char *k_status_menu[] = {
    "Units",
    "X/Y location",
    "Zoom Percentage",
    "Snap status",
    "Graphics API",
    "fps",
};

_Static_assert(sizeof k_status_menu / sizeof k_status_menu[0] == UCAD_STATUS_COUNT,
               "status menu titles");

int ucad_status_menu_count(void)
{
    return UCAD_STATUS_COUNT;
}

int ucad_status_menu_id(int index)
{
    if (index < 0 || index >= UCAD_STATUS_COUNT) {
        return 0;
    }
    return UCAD_MENU_STATUS + index;
}

const char *ucad_status_menu_title(int index)
{
    if (index < 0 || index >= UCAD_STATUS_COUNT) {
        return "";
    }
    return k_status_menu[index];
}

int ucad_shell_status_shown(const UcadShell *shell, int index)
{
    if (!shell || index < 0 || index >= UCAD_STATUS_COUNT) {
        return 0;
    }
    return shell->status_show[index] ? 1 : 0;
}

void ucad_shell_toggle_status(UcadShell *shell, int id)
{
    int index = id - UCAD_MENU_STATUS;
    if (!shell || index < 0 || index >= UCAD_STATUS_COUNT) {
        return;
    }
    shell->status_show[index] = !shell->status_show[index];
}

static void begin_units_edit(UcadShell *shell, const UcadDrawing *drawing)
{
    char text[32];
    ucad_units_angle_text(drawing ? drawing->angbase : 0.0, text, sizeof text);
    snprintf(shell->units_text, sizeof shell->units_text, "%s", text);
    shell->units_len = (int)strlen(shell->units_text);
    shell->units_caret = shell->units_len;
    shell->units_edit = 1;
    shell->units_menu = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static int commit_units_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->units_edit) {
        return 1;
    }
    char *end = NULL;
    double degrees = shell->units_text[0] ? strtod(shell->units_text, &end) : 0.0;
    if (!shell->units_text[0] || !end || *end || !ucad_units_set_angle_deg(drawing, degrees)) {
        snprintf(shell->status, sizeof shell->status, "Angle must be from 0.0 to 359.9");
        return 0;
    }
    shell->units_edit = 0;
    return 1;
}

static void units_insert(UcadShell *shell, char ch)
{
    if (shell->units_len >= (int)sizeof shell->units_text - 1) {
        return;
    }
    int caret = shell->units_caret;
    if (caret < 0 || caret > shell->units_len) {
        caret = shell->units_len;
    }
    memmove(shell->units_text + caret + 1, shell->units_text + caret, (size_t)(shell->units_len - caret + 1));
    shell->units_text[caret] = ch;
    shell->units_len++;
    shell->units_caret = caret + 1;
}

static void open_units_menu(UcadShell *shell, const UcadDrawing *drawing, int menu)
{
    shell->units_edit = 0;
    shell->hatch_menu = 0;
    shell->text_menu = 0;
    shell->line_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    if (shell->units_menu == menu) {
        shell->units_menu = 0;
        return;
    }
    shell->units_menu = menu;
    int selected = ucad_units_choice_selected(drawing, menu);
    int count = ucad_units_choice_count(menu);
    shell->units_scroll = selected;
    if (shell->units_scroll > count - 1) {
        shell->units_scroll = count - 1;
    }
    if (shell->units_scroll < 0) {
        shell->units_scroll = 0;
    }
}

void ucad_units_scroll(UcadShell *shell, double dy)
{
    if (!shell || !shell->units_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->units_scroll--;
    } else {
        shell->units_scroll++;
    }
    int count = ucad_units_choice_count(shell->units_menu);
    if (shell->units_scroll > count - 1) {
        shell->units_scroll = count - 1;
    }
    if (shell->units_scroll < 0) {
        shell->units_scroll = 0;
    }
}

void ucad_units_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_UNITS_CHOICE) {
        int menu = shell->units_menu;
        if (ucad_units_apply_choice(drawing, menu, hit->value)) {
            shell->units_menu = 0;
            if (menu == UCAD_UNITS_MENU_BASE && hit->value == 4) {
                begin_units_edit(shell, drawing);
            }
        }
        return;
    }
    if (hit->part == UCAD_UNITS_DISMISS) {
        shell->units_menu = 0;
        shell->units_edit = 0;
        return;
    }
    if (shell->units_edit && hit->part != UCAD_UNITS_CUSTOM) {
        if (!commit_units_edit(shell, drawing)) {
            shell->units_edit = 0;
        }
    }
    int bit = 0;
    if (hit->part == UCAD_UNITS_LENGTH) {
        bit = UCAD_UNITS_OPEN_LENGTH;
    } else if (hit->part == UCAD_UNITS_ANGLE) {
        bit = UCAD_UNITS_OPEN_ANGLE;
    } else if (hit->part == UCAD_UNITS_INSERT) {
        bit = UCAD_UNITS_OPEN_INSERT;
    } else if (hit->part == UCAD_UNITS_DIR) {
        bit = UCAD_UNITS_OPEN_DIR;
    } else if (hit->part == UCAD_UNITS_LIGHT) {
        bit = UCAD_UNITS_OPEN_LIGHT;
    }
    if (bit) {
        shell->units_open ^= bit;
        if (!(shell->units_open & bit) && units_menu_section(shell->units_menu) == bit) {
            shell->units_menu = 0;
        }
        return;
    }
    if (hit->part == UCAD_UNITS_CUSTOM) {
        begin_units_edit(shell, drawing);
        return;
    }
    int menu = ucad_units_menu_for(hit->part);
    if (menu) {
        open_units_menu(shell, drawing, menu);
        return;
    }
    shell->units_menu = 0;
}

int ucad_units_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->units_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->units_menu) {
            shell->units_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    if (is_text) {
        int dot = text == '.';
        int digit = text >= '0' && text <= '9';
        if (!digit && !dot) {
            return 1;
        }
        if (dot) {
            for (int i = 0; i < shell->units_len; i++) {
                if (shell->units_text[i] == '.') {
                    return 1;
                }
            }
        }
        units_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->units_edit = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_units_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->units_caret > 0) {
            int caret = shell->units_caret;
            memmove(shell->units_text + caret - 1, shell->units_text + caret,
                    (size_t)(shell->units_len - caret + 1));
            shell->units_caret = caret - 1;
            shell->units_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->units_caret > 0) {
        shell->units_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->units_caret < shell->units_len) {
        shell->units_caret++;
        return 1;
    }
    return 1;
}

static int hatch_edit_section(int kind)
{
    if (kind == UCAD_HATCH_SCALE || kind == UCAD_HATCH_ANGLE) {
        return UCAD_HATCH_OPEN_APPEAR;
    }
    if (kind == UCAD_HATCH_TRANS || kind == UCAD_HATCH_GAP) {
        return UCAD_HATCH_OPEN_BEHAVE;
    }
    return 0;
}

static void hatch_insert(UcadShell *shell, char ch)
{
    if (shell->hatch_len >= (int)sizeof shell->hatch_text - 1) {
        return;
    }
    int caret = shell->hatch_caret;
    if (caret < 0 || caret > shell->hatch_len) {
        caret = shell->hatch_len;
    }
    memmove(shell->hatch_text + caret + 1, shell->hatch_text + caret, (size_t)(shell->hatch_len - caret + 1));
    shell->hatch_text[caret] = ch;
    shell->hatch_len++;
    shell->hatch_caret = caret + 1;
}

static void begin_hatch_edit(UcadShell *shell, const UcadDrawing *drawing, int kind)
{
    char text[32];
    ucad_hatch_value_text(drawing, kind, text, sizeof text);
    snprintf(shell->hatch_text, sizeof shell->hatch_text, "%s", text);
    shell->hatch_len = (int)strlen(shell->hatch_text);
    shell->hatch_caret = shell->hatch_len;
    shell->hatch_edit = kind;
    shell->hatch_menu = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static int commit_hatch_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->hatch_edit) {
        return 1;
    }
    int kind = shell->hatch_edit;
    char *end = NULL;
    double number = shell->hatch_text[0] ? strtod(shell->hatch_text, &end) : 0.0;
    int ok = shell->hatch_text[0] && end && *end == 0;
    if (ok && kind == UCAD_HATCH_SCALE) {
        ok = ucad_hatch_set_scale(drawing, number);
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "Scale must be greater than 0");
        }
    } else if (ok && kind == UCAD_HATCH_ANGLE) {
        ok = ucad_hatch_set_angle(drawing, number);
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "Angle must be a number");
        }
    } else if (ok && kind == UCAD_HATCH_TRANS) {
        ok = end && *end == 0 && number >= 0.0 && number <= 90.0 && number == (double)(int)number;
        if (ok) {
            ok = ucad_hatch_set_trans(drawing, (int)number);
        }
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "Transparency must be from 0 to 90");
        }
    } else if (ok && kind == UCAD_HATCH_GAP) {
        ok = ucad_hatch_set_gap(drawing, number);
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "Gap tolerance must be 0 or greater");
        }
    } else {
        ok = 0;
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    }
    if (ok) {
        shell->hatch_edit = 0;
    }
    return ok;
}

static void open_hatch_color(UcadShell *shell)
{
    shell->hatch_edit = 0;
    shell->units_menu = 0;
    shell->text_menu = 0;
    shell->line_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    shell->hatch_menu = 0;
    if (shell->palette_on == 5) {
        shell->palette_on = 0;
        return;
    }
    shell->palette_on = 5;
}

static void open_hatch_menu(UcadShell *shell, const UcadDrawing *drawing, int menu)
{
    shell->hatch_edit = 0;
    shell->units_menu = 0;
    shell->text_menu = 0;
    shell->line_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    if (shell->palette_on == 5) {
        shell->palette_on = 0;
    }
    if (shell->hatch_menu == menu) {
        shell->hatch_menu = 0;
        return;
    }
    shell->hatch_menu = menu;
    int selected = ucad_hatch_choice_selected(drawing, menu);
    int count = ucad_hatch_choice_count(menu);
    shell->hatch_scroll = selected;
    if (shell->hatch_scroll > count - 1) {
        shell->hatch_scroll = count - 1;
    }
    if (shell->hatch_scroll < 0) {
        shell->hatch_scroll = 0;
    }
}

void ucad_hatch_scroll(UcadShell *shell, double dy)
{
    if (!shell || !shell->hatch_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->hatch_scroll--;
    } else {
        shell->hatch_scroll++;
    }
    int count = ucad_hatch_choice_count(shell->hatch_menu);
    if (shell->hatch_scroll > count - 1) {
        shell->hatch_scroll = count - 1;
    }
    if (shell->hatch_scroll < 0) {
        shell->hatch_scroll = 0;
    }
}

void ucad_hatch_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_HATCH_CHOICE) {
        int menu = shell->hatch_menu;
        if (shell->palette_on == 5) {
            menu = UCAD_HATCH_MENU_COLOR;
        }
        if (ucad_hatch_apply_choice(drawing, menu, hit->value)) {
            shell->hatch_menu = 0;
            if (shell->palette_on == 5) {
                shell->palette_on = 0;
            }
        }
        return;
    }
    if (hit->part == UCAD_HATCH_DISMISS) {
        shell->hatch_menu = 0;
        shell->hatch_edit = 0;
        return;
    }
    if (shell->hatch_edit && hit->part != shell->hatch_edit) {
        if (!commit_hatch_edit(shell, drawing)) {
            shell->hatch_edit = 0;
        }
    }
    int bit = 0;
    if (hit->part == UCAD_HATCH_APPEAR) {
        bit = UCAD_HATCH_OPEN_APPEAR;
    } else if (hit->part == UCAD_HATCH_BEHAVE) {
        bit = UCAD_HATCH_OPEN_BEHAVE;
    }
    if (bit) {
        shell->hatch_open ^= bit;
        if (!(shell->hatch_open & bit) && hatch_menu_section(shell->hatch_menu) == bit) {
            shell->hatch_menu = 0;
        }
        if (!(shell->hatch_open & bit) && bit == UCAD_HATCH_OPEN_APPEAR && shell->palette_on == 5) {
            shell->palette_on = 0;
        }
        if (!(shell->hatch_open & bit) && hatch_edit_section(shell->hatch_edit) == bit) {
            shell->hatch_edit = 0;
        }
        return;
    }
    if (hit->part == UCAD_HATCH_ASSOC) {
        ucad_hatch_set_assoc(drawing, drawing && drawing->hatch_assoc ? 0 : 1);
        shell->hatch_menu = 0;
        return;
    }
    if (hit->part == UCAD_HATCH_ISLAND) {
        ucad_hatch_set_island(drawing, drawing && drawing->hatch_island ? 0 : 1);
        shell->hatch_menu = 0;
        return;
    }
    if (hit->part == UCAD_HATCH_SCALE || hit->part == UCAD_HATCH_ANGLE || hit->part == UCAD_HATCH_TRANS ||
        hit->part == UCAD_HATCH_GAP) {
        begin_hatch_edit(shell, drawing, hit->part);
        return;
    }
    int menu = ucad_hatch_menu_for(hit->part);
    if (menu == UCAD_HATCH_MENU_COLOR) {
        open_hatch_color(shell);
        return;
    }
    if (menu) {
        open_hatch_menu(shell, drawing, menu);
        return;
    }
    shell->hatch_menu = 0;
}

int ucad_hatch_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->hatch_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->hatch_menu) {
            shell->hatch_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    int kind = shell->hatch_edit;
    if (is_text) {
        int digit = text >= '0' && text <= '9';
        int dot = text == '.' && kind != UCAD_HATCH_TRANS;
        int minus = text == '-' && kind == UCAD_HATCH_ANGLE && shell->hatch_caret == 0;
        if (!digit && !dot && !minus) {
            return 1;
        }
        if (dot) {
            for (int i = 0; i < shell->hatch_len; i++) {
                if (shell->hatch_text[i] == '.') {
                    return 1;
                }
            }
        }
        if (minus) {
            for (int i = 0; i < shell->hatch_len; i++) {
                if (shell->hatch_text[i] == '-') {
                    return 1;
                }
            }
        }
        hatch_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->hatch_edit = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_hatch_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->hatch_caret > 0) {
            int caret = shell->hatch_caret;
            memmove(shell->hatch_text + caret - 1, shell->hatch_text + caret,
                    (size_t)(shell->hatch_len - caret + 1));
            shell->hatch_caret = caret - 1;
            shell->hatch_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_DELETE) {
        if (shell->hatch_caret >= 0 && shell->hatch_caret < shell->hatch_len) {
            memmove(shell->hatch_text + shell->hatch_caret, shell->hatch_text + shell->hatch_caret + 1,
                    (size_t)(shell->hatch_len - shell->hatch_caret));
            shell->hatch_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->hatch_caret > 0) {
        shell->hatch_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->hatch_caret < shell->hatch_len) {
        shell->hatch_caret++;
        return 1;
    }
    return 1;
}

static int commit_layer_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->layer_edit) {
        return 1;
    }
    int rc = ucad_layer_rename(drawing, shell->layer_row, shell->layer_text);
    if (rc == 1) {
        shell->layer_edit = 0;
        return 1;
    }
    if (rc < 0) {
        snprintf(shell->status, sizeof shell->status, "A layer with that name exists");
    } else {
        snprintf(shell->status, sizeof shell->status, "Invalid layer name");
    }
    return 0;
}

static void begin_layer_edit(UcadShell *shell, const UcadDrawing *drawing, int index)
{
    if (!shell || !drawing || index < 0 || index >= drawing->layer_count || !drawing->layers) {
        return;
    }
    shell->layer_row = index;
    shell->layer_edit = 1;
    shell->palette_on = 0;
    if (shell->layer_delete_phase) {
        shell->layer_delete_phase = 0;
        shell->layer_delete_index = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
    }
    snprintf(shell->layer_text, sizeof shell->layer_text, "%s", drawing->layers[index].name);
    shell->layer_len = (int)strlen(shell->layer_text);
    shell->layer_caret = shell->layer_len;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static void shift_layer_index(int *choice, int removed, int count)
{
    if (!choice) {
        return;
    }
    if (*choice == removed) {
        if (*choice >= count) {
            *choice = count - 1;
        }
    } else if (*choice > removed) {
        (*choice)--;
    }
    if (*choice < 0) {
        *choice = 0;
    }
}

static void reveal_layer_row(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, int index)
{
    if (!shell || !layout || index < 0) {
        return;
    }
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    if (!geom.open) {
        return;
    }
    int card = -1;
    for (int i = 0; i < geom.ncard; i++) {
        if (geom.cards[i].kind == UCAD_CARD_LAYERS) {
            card = i;
        }
    }
    if (card < 0) {
        return;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    UcadLayerBoxes boxes;
    ucad_layer_boxes(scale, geom.cards[card].x, &boxes);
    float screen_y = geom.cards[card].y + boxes.pad + (float)(index + 1) * boxes.row_h;
    float view_top = geom.body;
    float view_bot = geom.y + geom.h;
    float delta = 0.0f;
    if (screen_y < view_top) {
        delta = screen_y - view_top;
    } else if (screen_y + boxes.row_h > view_bot) {
        delta = screen_y + boxes.row_h - view_bot;
    }
    shell->panel_scroll += delta;
    float view_h = view_bot - view_top;
    float max_scroll = geom.content_h - view_h;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    if (shell->panel_scroll < 0.0f) {
        shell->panel_scroll = 0.0f;
    }
    if (shell->panel_scroll > max_scroll) {
        shell->panel_scroll = max_scroll;
    }
}

static int layer_char_ok(unsigned codepoint)
{
    if (codepoint < 32 || codepoint > 126) {
        return 0;
    }
    return codepoint != '<' && codepoint != '>' && codepoint != '/' && codepoint != '\\' && codepoint != '"' &&
           codepoint != ':' && codepoint != ';' && codepoint != '?' && codepoint != '*' && codepoint != '|' &&
           codepoint != ',' && codepoint != '=' && codepoint != '`';
}

static void open_layer_prompt(UcadShell *shell)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static void finish_layer_delete_prompt(UcadShell *shell, const char *status)
{
    shell->layer_delete_phase = 0;
    shell->layer_delete_index = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    if (status) {
        snprintf(shell->status, sizeof shell->status, "%s", status);
    }
}

static int layer_index_ok(const UcadDrawing *drawing, int index)
{
    return drawing && drawing->layers && index >= 0 && index < drawing->layer_count;
}

static void ask_layer_name(UcadShell *shell, const UcadDrawing *drawing)
{
    int index = 0;
    if (drawing && layer_index_ok(drawing, drawing->current_layer)) {
        index = drawing->current_layer;
    }
    shell->layer_delete_phase = 1;
    shell->layer_delete_index = index;
    open_layer_prompt(shell);
    const char *name = layer_index_ok(drawing, index) ? drawing->layers[index].name : "";
    snprintf(shell->status, sizeof shell->status, "Enter layer name or [?] <%s>:", name);
}

static void ask_layer_confirm(UcadShell *shell, const UcadDrawing *drawing, int index)
{
    shell->layer_delete_phase = 2;
    shell->layer_delete_index = index;
    open_layer_prompt(shell);
    snprintf(shell->status, sizeof shell->status, "Delete layer \"%s\" and its objects? [Yes/No] <N>",
             drawing->layers[index].name);
}

static void list_layer_names(UcadShell *shell, const UcadDrawing *drawing)
{
    char list[300];
    size_t used = 0;
    list[0] = 0;
    int more = 0;
    if (drawing && drawing->layers) {
        for (int i = 0; i < drawing->layer_count; i++) {
            const char *name = drawing->layers[i].name;
            size_t n = strlen(name);
            size_t extra = (used > 0 ? 2 : 0) + n;
            if (used + extra + 4 >= sizeof list) {
                more = 1;
                break;
            }
            if (used > 0) {
                list[used++] = ',';
                list[used++] = ' ';
                list[used] = 0;
            }
            memcpy(list + used, name, n);
            used += n;
            list[used] = 0;
        }
    }
    if (more && used + 3 < sizeof list) {
        memcpy(list + used, "...", 4);
    }
    shell->layer_delete_phase = 1;
    open_layer_prompt(shell);
    snprintf(shell->status, sizeof shell->status, "Enter layer name or [?]: %s", list);
}

static void apply_layer_removed(UcadShell *shell, int index, int count)
{
    shift_layer_index(&shell->layer_row, index, count);
    if (shell->palette_on) {
        if (shell->palette_layer == index) {
            shell->palette_on = 0;
        } else {
            shift_layer_index(&shell->palette_layer, index, count);
        }
    }
}

/* purge deletes objects on the layer. Otherwise a layer with objects asks first. */
static void perform_layer_delete(UcadShell *shell, UcadDrawing *drawing, int index, int purge)
{
    if (!layer_index_ok(drawing, index)) {
        finish_layer_delete_prompt(shell, "No layer");
        return;
    }
    char name[256];
    snprintf(name, sizeof name, "%s", drawing->layers[index].name);
    if (drawing->layer_count <= 1) {
        finish_layer_delete_prompt(shell, "Cannot delete the only layer");
        return;
    }
    if (!purge && ucad_layer_has_objects(drawing, index)) {
        ask_layer_confirm(shell, drawing, index);
        return;
    }
    int rc = purge ? ucad_layer_delete(drawing, index) : ucad_layer_remove(drawing, index);
    if (rc == 0) {
        finish_layer_delete_prompt(shell, "Cannot delete the only layer");
        return;
    }
    if (rc < 0) {
        ask_layer_confirm(shell, drawing, index);
        return;
    }
    apply_layer_removed(shell, index, drawing->layer_count);
    finish_layer_delete_prompt(shell, NULL);
    snprintf(shell->status, sizeof shell->status, "Deleted layer %s", name);
}

static void take_line(const char *text, char *out, size_t out_n);
static int one_word(const char *text, char *out, size_t out_n);

static void answer_layer_delete(UcadShell *shell, UcadDrawing *drawing, const char *buffer)
{
    if (shell->layer_delete_phase == 1) {
        char name[256];
        take_line(buffer, name, sizeof name);
        if (!name[0]) {
            perform_layer_delete(shell, drawing, shell->layer_delete_index, 0);
            return;
        }
        if (strcmp(name, "?") == 0) {
            list_layer_names(shell, drawing);
            return;
        }
        int index = ucad_layer_find(drawing, name);
        if (index < 0) {
            shell->layer_delete_phase = 1;
            open_layer_prompt(shell);
            snprintf(shell->status, sizeof shell->status, "Cannot find layer %s", name);
            return;
        }
        perform_layer_delete(shell, drawing, index, 0);
        return;
    }
    char word[32];
    int single = one_word(buffer, word, sizeof word);
    int yes = single && (strcmp(word, "y") == 0 || strcmp(word, "yes") == 0);
    int no = single && (word[0] == 0 || strcmp(word, "n") == 0 || strcmp(word, "no") == 0);
    int cancel = single && (strcmp(word, "c") == 0 || strcmp(word, "cancel") == 0);
    if (no || cancel) {
        finish_layer_delete_prompt(shell, "*Cancel*");
        return;
    }
    if (!yes) {
        if (layer_index_ok(drawing, shell->layer_delete_index)) {
            ask_layer_confirm(shell, drawing, shell->layer_delete_index);
        } else {
            finish_layer_delete_prompt(shell, "No layer");
        }
        return;
    }
    perform_layer_delete(shell, drawing, shell->layer_delete_index, 1);
}

static void answer_label(UcadShell *shell, UcadDrawing *drawing, const char *buffer)
{
    char text[256];
    take_line(buffer, text, sizeof text);
    int line = shell->label_line;
    shell->label_phase = 0;
    shell->label_line = -1;
    shell->label_drag = 0;
    if (!text[0]) {
        snprintf(shell->status, sizeof shell->status, "*Cancel*");
        return;
    }
    double side = drawing ? ucad_line_label_default_side(drawing, line, 0.0) : 0.0;
    if (!drawing || !ucad_line_label_set(drawing, line, text, 0.5, side, 0.0)) {
        snprintf(shell->status, sizeof shell->status, "No line");
        return;
    }
    shell->label_entity = line;
    snprintf(shell->status, sizeof shell->status, "Label");
}

static void layer_insert(UcadShell *shell, char ch)
{
    if (shell->layer_len >= (int)sizeof shell->layer_text - 1) {
        return;
    }
    int caret = shell->layer_caret;
    if (caret < 0 || caret > shell->layer_len) {
        caret = shell->layer_len;
    }
    memmove(shell->layer_text + caret + 1, shell->layer_text + caret, (size_t)(shell->layer_len - caret + 1));
    shell->layer_text[caret] = ch;
    shell->layer_len++;
    shell->layer_caret = caret + 1;
}

void ucad_layer_click(UcadShell *shell, UcadDrawing *drawing, const UcadLayout *layout, const UcadPanelHit *hit,
                      double now)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_LAYER_DISMISS || hit->part == 0) {
        if (shell->layer_edit && !commit_layer_edit(shell, drawing)) {
            shell->layer_edit = 0;
        }
        shell->palette_on = 0;
        return;
    }
    if (hit->part == UCAD_LAYER_SWATCH) {
        if (shell->layer_edit && !commit_layer_edit(shell, drawing)) {
            return;
        }
        if (shell->layer_delete_phase) {
            finish_layer_delete_prompt(shell, "Ready");
        }
        ucad_layer_set_color(drawing, shell->palette_layer, hit->value);
        shell->palette_on = 0;
        return;
    }
    if (shell->layer_edit && !commit_layer_edit(shell, drawing)) {
        return;
    }
    if (hit->part != UCAD_LAYER_REMOVE && shell->layer_delete_phase) {
        finish_layer_delete_prompt(shell, "Ready");
    }
    if (hit->part == UCAD_LAYER_ADD) {
        int added = ucad_layer_add(drawing);
        if (added < 0) {
            snprintf(shell->status, sizeof shell->status, "Too many layers");
            return;
        }
        shell->layer_row = added;
        shell->palette_on = 0;
        reveal_layer_row(shell, layout, drawing, added);
        return;
    }
    if (hit->part == UCAD_LAYER_REMOVE) {
        perform_layer_delete(shell, drawing, hit->row, 0);
        return;
    }
    int row = hit->row;
    if (!drawing || !drawing->layers || row < 0 || row >= drawing->layer_count) {
        return;
    }
    shell->layer_row = row;
    if (hit->part == UCAD_LAYER_BULB) {
        ucad_layer_set_off(drawing, row, !drawing->layers[row].off);
        return;
    }
    if (hit->part == UCAD_LAYER_ACTIVE) {
        ucad_layer_set_current(drawing, row);
        return;
    }
    if (hit->part == UCAD_LAYER_COLOR || hit->part == UCAD_LAYER_LTYPE || hit->part == UCAD_LAYER_LWEIGHT) {
        int mode = 1;
        if (hit->part == UCAD_LAYER_LTYPE) {
            mode = 2;
        } else if (hit->part == UCAD_LAYER_LWEIGHT) {
            mode = 3;
        }
        if (shell->palette_on == mode && shell->palette_layer == row) {
            shell->palette_on = 0;
            return;
        }
        shell->palette_on = mode;
        shell->palette_layer = row;
        return;
    }
    if (hit->part == UCAD_LAYER_CHOICE) {
        int applied = 0;
        if (shell->palette_on == 2) {
            applied = ucad_layer_apply_ltype_choice(drawing, shell->palette_layer, hit->value);
        } else if (shell->palette_on == 3) {
            applied = ucad_layer_apply_lineweight_choice(drawing, shell->palette_layer, hit->value);
        }
        if (applied) {
            shell->palette_on = 0;
        }
        return;
    }
    if (hit->part == UCAD_LAYER_NAME) {
        int doubled = shell->layer_click_time > 0.0 && shell->layer_click_row == row && now > shell->layer_click_time &&
                      (now - shell->layer_click_time) <= 0.4;
        shell->layer_click_row = row;
        shell->layer_click_time = now;
        if (doubled) {
            begin_layer_edit(shell, drawing, row);
        }
    }
}

int ucad_layer_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->layer_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->palette_on) {
            shell->palette_on = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    if (is_text) {
        if (!layer_char_ok(text)) {
            return 1;
        }
        layer_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->layer_edit = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_layer_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->layer_caret > 0) {
            int caret = shell->layer_caret;
            memmove(shell->layer_text + caret - 1, shell->layer_text + caret,
                    (size_t)(shell->layer_len - caret + 1));
            shell->layer_caret = caret - 1;
            shell->layer_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->layer_caret > 0) {
        shell->layer_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->layer_caret < shell->layer_len) {
        shell->layer_caret++;
        return 1;
    }
    if (key == UCAD_KEY_SPACE) {
        layer_insert(shell, ' ');
        return 1;
    }
    return 1;
}

static void clear_file_card(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    int asking = shell->file_phase != 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    shell->file_scroll = 0;
    shell->file_press = 0;
    shell->file_phase = 0;
    if (!asking) {
        return;
    }
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "Ready");
}

void ucad_panel_collapse(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    shell->card_count = 0;
    shell->panel_open = 0;
    shell->panel_user = 0;
    shell->panel_width = 0.0f;
    shell->panel_scroll = 0.0f;
    shell->panel_drag = 0;
    shell->panel_reveal = -1;
    shell->layer_edit = 0;
    shell->palette_on = 0;
    shell->units_menu = 0;
    shell->units_edit = 0;
    shell->units_scroll = 0;
    shell->hatch_menu = 0;
    shell->hatch_edit = 0;
    shell->hatch_scroll = 0;
    shell->text_menu = 0;
    shell->text_edit = 0;
    shell->text_scroll = 0;
    shell->line_menu = 0;
    shell->line_edit = 0;
    shell->line_scroll = 0;
    shell->dims_menu = 0;
    shell->dims_edit = 0;
    shell->dims_scroll = 0;
    shell->settings_drag = 0;
    clear_file_card(shell);
}

void ucad_panel_close_card(UcadShell *shell, int index)
{
    if (!shell || index < 0 || index >= shell->card_count) {
        return;
    }
    int kind = shell->cards[index];
    memmove(&shell->cards[index], &shell->cards[index + 1],
            (size_t)(shell->card_count - index - 1) * sizeof shell->cards[0]);
    if (kind == UCAD_CARD_LAYERS) {
        shell->layer_edit = 0;
        if (shell->palette_on >= 1 && shell->palette_on <= 3) {
            shell->palette_on = 0;
        }
    }
    if (kind == UCAD_CARD_UNITS) {
        shell->units_menu = 0;
        shell->units_edit = 0;
        shell->units_scroll = 0;
    }
    if (kind == UCAD_CARD_HATCH) {
        shell->hatch_menu = 0;
        shell->hatch_edit = 0;
        shell->hatch_scroll = 0;
        if (shell->palette_on == 5) {
            shell->palette_on = 0;
        }
    }
    if (kind == UCAD_CARD_TEXT) {
        shell->text_menu = 0;
        shell->text_edit = 0;
        shell->text_scroll = 0;
    }
    if (kind == UCAD_CARD_LINE) {
        shell->line_menu = 0;
        shell->line_edit = 0;
        shell->line_scroll = 0;
        if (shell->palette_on == 4) {
            shell->palette_on = 0;
        }
    }
    if (kind == UCAD_CARD_DIM) {
        shell->dims_menu = 0;
        shell->dims_edit = 0;
        shell->dims_scroll = 0;
    }
    if (kind == UCAD_CARD_FILE) {
        clear_file_card(shell);
    }
    if (kind == UCAD_CARD_SETTINGS) {
        shell->settings_drag = 0;
    }
    shell->card_count--;
    if (shell->card_count <= 0) {
        ucad_panel_collapse(shell);
    }
}

void ucad_panel_scroll(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, double dy)
{
    if (!shell) {
        return;
    }
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    float view_h = geom.y + geom.h - geom.body;
    float max_scroll = geom.content_h - view_h;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    shell->panel_scroll -= (float)dy;
    if (shell->panel_scroll < 0.0f) {
        shell->panel_scroll = 0.0f;
    }
    if (shell->panel_scroll > max_scroll) {
        shell->panel_scroll = max_scroll;
    }
}

void ucad_panel_drag_to(UcadShell *shell, float window_w, float window_h, float scale, float cursor_x)
{
    (void)window_h;
    if (!shell || !shell->panel_open) {
        return;
    }
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float min_w = 0.0f;
    float max_w = 0.0f;
    panel_limits(window_w, scale, &min_w, &max_w);
    float gap = ucad_chrome_gap(scale);
    float width = window_w - gap - cursor_x - gap * 0.5f;
    if (width < min_w) {
        width = min_w;
    }
    if (width > max_w) {
        width = max_w;
    }
    shell->panel_user = 1;
    shell->panel_width = width;
}

void ucad_panel_reveal(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing)
{
    if (!shell || shell->panel_reveal < 0) {
        return;
    }
    int index = shell->panel_reveal;
    shell->panel_reveal = -1;
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
    if (!geom.open || index < 0 || index >= geom.ncard) {
        return;
    }
    float view_top = geom.body;
    float view_h = geom.y + geom.h - geom.body;
    if (view_h < 1.0f) {
        return;
    }
    float top = geom.cards[index].y + geom.scroll - view_top;
    float height = geom.cards[index].h;
    if (top < shell->panel_scroll) {
        shell->panel_scroll = top;
    } else if (top + height > shell->panel_scroll + view_h) {
        shell->panel_scroll = top + height - view_h;
    }
    float max_scroll = geom.content_h - view_h;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    if (shell->panel_scroll < 0.0f) {
        shell->panel_scroll = 0.0f;
    }
    if (shell->panel_scroll > max_scroll) {
        shell->panel_scroll = max_scroll;
    }
}

int ucad_shell_activity_at(const UcadLayout *layout, float x, float y)
{
    const UcadViewport *bar = &layout->activity;
    if (x < bar->x || x >= bar->x + bar->w || y < bar->y || y >= bar->y + bar->h) {
        return -1;
    }
    float stride = bar->w;
    if (stride < 1.0f) {
        return -1;
    }
    float y0 = bar->y + stride * 0.2f;
    int index = (int)floorf((y - y0) / stride);
    if (index < 0 || index > 2) {
        return -1;
    }
    return index;
}

static int tab_count_of(const UcadShell *shell)
{
    if (shell && shell->docs && shell->docs->count > 0) {
        return shell->docs->count;
    }
    return 1;
}

int ucad_tab_rect(const UcadShell *shell, const UcadLayout *layout, int index, float *x, float *y, float *w,
                  float *h)
{
    int count = tab_count_of(shell);
    if (!layout || index < 0 || index >= count || layout->tabs.h <= 0.0f || layout->tabs.w <= 0.0f) {
        return 0;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    float pad = snap(4.0f, scale);
    float sep = snap(4.0f, scale);
    if (pad < 1.0f) {
        pad = 1.0f;
    }
    if (sep < 1.0f) {
        sep = 1.0f;
    }
    float tab_h = layout->tabs.h - pad * 2.0f;
    if (tab_h < 1.0f) {
        return 0;
    }
    float inner = layout->tabs.w - pad * 2.0f;
    float gaps = sep * (float)(count - 1);
    if (inner <= gaps) {
        return 0;
    }
    float tab_w = snap(160.0f, scale);
    float fit = (inner - gaps) / (float)count;
    if (tab_w > fit) {
        tab_w = fit;
    }
    if (tab_w < 1.0f) {
        return 0;
    }
    if (x) {
        *x = layout->tabs.x + pad + (tab_w + sep) * (float)index;
    }
    if (y) {
        *y = layout->tabs.y + pad;
    }
    if (w) {
        *w = tab_w;
    }
    if (h) {
        *h = tab_h;
    }
    return 1;
}

int ucad_tab_at(const UcadShell *shell, const UcadLayout *layout, float x, float y)
{
    int count = tab_count_of(shell);
    for (int i = 0; i < count; i++) {
        float tx = 0.0f;
        float ty = 0.0f;
        float tw = 0.0f;
        float th = 0.0f;
        if (!ucad_tab_rect(shell, layout, i, &tx, &ty, &tw, &th)) {
            continue;
        }
        if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
            return i;
        }
    }
    return -1;
}

int ucad_tab_close_rect(const UcadShell *shell, const UcadLayout *layout, int index, float *x, float *y, float *w,
                        float *h)
{
    float tx = 0.0f;
    float ty = 0.0f;
    float tw = 0.0f;
    float th = 0.0f;
    if (!layout || !ucad_tab_rect(shell, layout, index, &tx, &ty, &tw, &th)) {
        return 0;
    }
    float scale = layout->scale > 0.0f ? layout->scale : 1.0f;
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float mark = 8.0f * text_scale;
    float box = mark + 2.0f * scale;
    float inset = 4.0f * scale;
    if (box + inset * 2.0f > tw || box + 2.0f > th) {
        return 0;
    }
    if (x) {
        *x = tx + tw - inset - box;
    }
    if (y) {
        *y = ty + (th - box) * 0.5f;
    }
    if (w) {
        *w = box;
    }
    if (h) {
        *h = box;
    }
    return 1;
}

int ucad_tab_close_at(const UcadShell *shell, const UcadLayout *layout, float x, float y)
{
    int count = tab_count_of(shell);
    for (int i = 0; i < count; i++) {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float w0 = 0.0f;
        float h0 = 0.0f;
        if (!ucad_tab_close_rect(shell, layout, i, &x0, &y0, &w0, &h0)) {
            continue;
        }
        if (x >= x0 && x < x0 + w0 && y >= y0 && y < y0 + h0) {
            return i;
        }
    }
    return -1;
}

static void insert_char(UcadShell *shell, char ch)
{
    if (shell->command_len >= (int)sizeof shell->command - 1) {
        return;
    }
    int caret = shell->caret;
    if (caret < 0 || caret > shell->command_len) {
        caret = shell->command_len;
    }
    memmove(shell->command + caret + 1, shell->command + caret,
            (size_t)(shell->command_len - caret + 1));
    shell->command[caret] = ch;
    shell->command_len++;
    shell->caret = caret + 1;
}

int ucad_shell_text(UcadShell *shell, unsigned codepoint)
{
    if (codepoint < 32 || codepoint > 126) {
        return UCAD_SHELL_IGNORED;
    }
    if (codepoint == ' ' && !shell->command_open) {
        return UCAD_SHELL_IGNORED;
    }
    if (!shell->command_open) {
        shell->command_open = 1;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
    }
    insert_char(shell, (char)codepoint);
    return UCAD_SHELL_HANDLED;
}

/* Alphabetical, so the first prefix match is the shortest name. */
static const char *k_commands[] = {
    "-units",
    "arc",
    "break",
    "circle",
    "close",
    "copy",
    "dimangular",
    "dimdiameter",
    "dimlinear",
    "dimradius",
    "dstyle",
    "dxfcvt",
    "erase",
    "explode",
    "fillet",
    "gain",
    "hatch",
    "help",
    "join",
    "line",
    "linetype",
    "lstyle",
    "ltype",
    "lweight",
    "mirror",
    "move",
    "mtext",
    "new",
    "open",
    "osnap",
    "pan",
    "ppu",
    "quit",
    "rect",
    "rectangle",
    "rotate",
    "save",
    "sens",
    "settings",
    "settingsglobalload",
    "settingsglobalsave",
    "settingsprojectload",
    "settingsprojectsave",
    "smooth",
    "snap",
    "text",
    "trackpad",
    "trim",
    "units",
    "zoom",
    "zoomfactor",
};

static int command_span(const UcadShell *shell, int *start, int *len, int *has_space, int *has_argument)
{
    const char *text = shell->command;
    int n = shell->command_len;
    if (n < 0) {
        n = 0;
    }
    if (n > (int)sizeof shell->command - 1) {
        n = (int)sizeof shell->command - 1;
    }
    int i = 0;
    while (i < n && text[i] == ' ') {
        i++;
    }
    *start = i;
    while (i < n && text[i] != ' ') {
        i++;
    }
    *len = i - *start;
    *has_space = i < n && text[i] == ' ';
    while (i < n && text[i] == ' ') {
        i++;
    }
    *has_argument = i < n;
    return *len > 0;
}

static const char *match_command(const char *token, int token_len)
{
    /* "tr" is trim. "text" sorts ahead of "trackpad", so a one-letter t stays trackpad.
       "te" matches text. "tra" still matches trackpad.
       "h" stays help. "ha" matches hatch, which sorts ahead of help.
       "m" stays move. "mi" matches mirror, which sorts ahead of move.
       "mt" matches mtext. "cp" is copy. "c" still matches circle, which sorts first.
       "sgs", "sgl", "sps", and "spl" are exact aliases. "sg" and "sp" stay unmatched,
       so "s" is still save and "sna" is still snap. */
    if (token_len == 2 && tolower((unsigned char)token[0]) == 't' && tolower((unsigned char)token[1]) == 'r') {
        return "trim";
    }
    if (token_len == 1 && tolower((unsigned char)token[0]) == 't') {
        return "trackpad";
    }
    if (token_len == 1 && tolower((unsigned char)token[0]) == 'h') {
        return "help";
    }
    if (token_len == 1 && tolower((unsigned char)token[0]) == 'm') {
        return "move";
    }
    if (token_len == 2 && tolower((unsigned char)token[0]) == 'c' && tolower((unsigned char)token[1]) == 'p') {
        return "copy";
    }
    if (token_len == 3 && tolower((unsigned char)token[0]) == 's' && tolower((unsigned char)token[1]) == 'g' &&
        tolower((unsigned char)token[2]) == 's') {
        return "settingsglobalsave";
    }
    if (token_len == 3 && tolower((unsigned char)token[0]) == 's' && tolower((unsigned char)token[1]) == 'g' &&
        tolower((unsigned char)token[2]) == 'l') {
        return "settingsglobalload";
    }
    if (token_len == 3 && tolower((unsigned char)token[0]) == 's' && tolower((unsigned char)token[1]) == 'p' &&
        tolower((unsigned char)token[2]) == 's') {
        return "settingsprojectsave";
    }
    if (token_len == 3 && tolower((unsigned char)token[0]) == 's' && tolower((unsigned char)token[1]) == 'p' &&
        tolower((unsigned char)token[2]) == 'l') {
        return "settingsprojectload";
    }
    /* dimangular sorts ahead of dimlinear. d, di, and dim stay dimlinear.
       dima is dimangular, dimd is dimdiameter, diml is dimlinear, and dimr is dimradius. */
    if ((token_len == 1 && tolower((unsigned char)token[0]) == 'd') ||
        (token_len == 2 && tolower((unsigned char)token[0]) == 'd' && tolower((unsigned char)token[1]) == 'i') ||
        (token_len == 3 && tolower((unsigned char)token[0]) == 'd' && tolower((unsigned char)token[1]) == 'i' &&
         tolower((unsigned char)token[2]) == 'm')) {
        return "dimlinear";
    }
    int count = (int)(sizeof k_commands / sizeof k_commands[0]);
    for (int i = 0; i < count; i++) {
        const char *name = k_commands[i];
        int name_len = (int)strlen(name);
        if (token_len > name_len) {
            continue;
        }
        int same = 1;
        for (int j = 0; j < token_len; j++) {
            if (tolower((unsigned char)token[j]) != (unsigned char)name[j]) {
                same = 0;
                break;
            }
        }
        if (same) {
            return name;
        }
    }
    /* Kept off the alphabetical list so "b" still completes to break. */
    const char *bd_cmd = "bd";
    int bd_len = (int)strlen(bd_cmd);
    if (token_len > 0 && token_len <= bd_len) {
        int same = 1;
        for (int j = 0; j < token_len; j++) {
            if (tolower((unsigned char)token[j]) != (unsigned char)bd_cmd[j]) {
                same = 0;
                break;
            }
        }
        if (same) {
            return bd_cmd;
        }
    }
    /* Kept off the alphabetical list so "l" still completes to line. "la" completes here. */
    const char *layer_cmd = "layer";
    int layer_len = (int)strlen(layer_cmd);
    if (token_len > 0 && token_len <= layer_len) {
        int same = 1;
        for (int j = 0; j < token_len; j++) {
            if (tolower((unsigned char)token[j]) != (unsigned char)layer_cmd[j]) {
                same = 0;
                break;
            }
        }
        if (same) {
            return layer_cmd;
        }
    }
    /* "la" is layer. "layd" is laydel, which stays off the list so "l" is still line. */
    const char *laydel_cmd = "laydel";
    int laydel_len = (int)strlen(laydel_cmd);
    if (token_len > 0 && token_len <= laydel_len) {
        int same = 1;
        for (int j = 0; j < token_len; j++) {
            if (tolower((unsigned char)token[j]) != (unsigned char)laydel_cmd[j]) {
                same = 0;
                break;
            }
        }
        if (same) {
            return laydel_cmd;
        }
    }
    /* "la" is layer and "layd" is laydel. "lab" is the prefix that reaches label. */
    const char *label_cmd = "label";
    int label_len = (int)strlen(label_cmd);
    if (token_len > 0 && token_len <= label_len) {
        int same = 1;
        for (int j = 0; j < token_len; j++) {
            if (tolower((unsigned char)token[j]) != (unsigned char)label_cmd[j]) {
                same = 0;
                break;
            }
        }
        if (same) {
            return label_cmd;
        }
    }
    return NULL;
}

static const char *completion_name(const UcadShell *shell, int *exact, int *has_space, int *has_argument)
{
    int start = 0;
    int len = 0;
    if (!command_span(shell, &start, &len, has_space, has_argument)) {
        return NULL;
    }
    const char *name = match_command(shell->command + start, len);
    if (name) {
        *exact = len == (int)strlen(name);
    }
    return name;
}

static void format_snap(const UcadShell *shell, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (!shell || !shell->grid_on) {
        snprintf(out, out_n, "off");
        return;
    }
    snprintf(out, out_n, "%.4g", shell->grid_spacing);
}

static void format_osnap(const UcadShell *shell, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!shell || !shell->osnap_on || shell->osnap_modes == 0) {
        snprintf(out, out_n, "off");
        return;
    }
    static const int bits[] = {UCAD_OSNAP_END, UCAD_OSNAP_MID, UCAD_OSNAP_CEN, UCAD_OSNAP_GCE,
                               UCAD_OSNAP_NOD, UCAD_OSNAP_QUA, UCAD_OSNAP_INT, UCAD_OSNAP_PER,
                               UCAD_OSNAP_TAN, UCAD_OSNAP_PAR, UCAD_OSNAP_NEA};
    static const char *names[] = {"end", "mid", "cen", "gce", "nod", "qua", "int", "per", "tan", "par", "nea"};
    int first = 1;
    for (int i = 0; i < 11; i++) {
        if (!(shell->osnap_modes & bits[i])) {
            continue;
        }
        size_t len = strlen(out);
        if (!first && len + 1 < out_n) {
            out[len++] = ',';
            out[len] = 0;
        }
        first = 0;
        len = strlen(out);
        snprintf(out + len, out_n - len, "%s", names[i]);
    }
}

static void command_value(const UcadShell *shell, const char *name, const UcadView *view,
                          const UcadTuning *tune, float scale, const UcadDrawing *drawing, char *out,
                          size_t out_n)
{
    if (out_n == 0) {
        return;
    }
    out[0] = 0;
    if (strcmp(name, "open") == 0 || strcmp(name, "save") == 0) {
        if (drawing && drawing->path[0] && drawing->name[0]) {
            snprintf(out, out_n, "%s", drawing->name);
        } else {
            snprintf(out, out_n, "-");
        }
    } else if (strcmp(name, "laydel") == 0) {
        snprintf(out, out_n, "name");
    } else if (strcmp(name, "ltype") == 0 || strcmp(name, "linetype") == 0) {
        int layer = drawing && drawing->current_layer >= 0 ? drawing->current_layer : 0;
        ucad_layer_ltype_text(drawing, layer, out, out_n);
    } else if (strcmp(name, "lweight") == 0) {
        int weight = -3;
        if (drawing && drawing->layers && drawing->current_layer >= 0 &&
            drawing->current_layer < drawing->layer_count) {
            weight = drawing->layers[drawing->current_layer].lineweight;
        }
        ucad_lineweight_text(weight, out, out_n);
    } else if (strcmp(name, "line") == 0 || strcmp(name, "rect") == 0 || strcmp(name, "rectangle") == 0 ||
               strcmp(name, "circle") == 0 || strcmp(name, "arc") == 0) {
        snprintf(out, out_n, "x,y");
    } else if (strcmp(name, "snap") == 0) {
        format_snap(shell, out, out_n);
    } else if (strcmp(name, "osnap") == 0) {
        format_osnap(shell, out, out_n);
    } else if (strcmp(name, "zoom") == 0) {
        double basis = scale > 0.0f ? (double)scale : 1.0;
        double percent = 100.0 * exp(view->target_log_ppu) / (UCAD_REFERENCE_LOGICAL_PX * basis);
        snprintf(out, out_n, "%.4g", percent);
    } else if (strcmp(name, "ppu") == 0) {
        snprintf(out, out_n, "%.6g", exp(view->target_log_ppu));
    } else if (strcmp(name, "pan") == 0) {
        snprintf(out, out_n, "%.4g, %.4g", view->target_center_x, view->target_center_y);
    } else if (strcmp(name, "smooth") == 0) {
        snprintf(out, out_n, "%.4g", tune->smooth_tau_sec);
    } else if (strcmp(name, "sens") == 0) {
        snprintf(out, out_n, "%.6g", tune->zoom_per_pixel);
    } else if (strcmp(name, "zoomfactor") == 0) {
        snprintf(out, out_n, "%.4g", tune->zoomfactor);
    } else if (strcmp(name, "gain") == 0) {
        snprintf(out, out_n, "%.4g", tune->pan_gain);
    } else if (strcmp(name, "trackpad") == 0) {
        snprintf(out, out_n, "%s", tune->precise_scroll_pans ? "pan" : "zoom");
    }
}

void ucad_shell_completion(const UcadShell *shell, const UcadView *view, const UcadTuning *tune,
                           float scale, const UcadDrawing *drawing, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!shell->command_open || shell->caret != shell->command_len || shell->draw_mode != UCAD_DRAW_NONE ||
        shell->pick_phase != UCAD_PICK_NONE || shell->text_phase != 0 || shell->text_edit || shell->line_edit ||
        shell->dims_edit || shell->file_edit) {
        return;
    }
    int exact = 0;
    int has_space = 0;
    int has_argument = 0;
    const char *name = completion_name(shell, &exact, &has_space, &has_argument);
    if (!name || has_argument || (has_space && !exact)) {
        return;
    }
    char value[80];
    command_value(shell, name, view, tune, scale, drawing, value, sizeof value);
    int start = 0;
    int len = 0;
    int ignored_space = 0;
    int ignored_argument = 0;
    command_span(shell, &start, &len, &ignored_space, &ignored_argument);
    const char *suffix = name + len;
    if (has_space) {
        if (value[0]) {
            snprintf(out, out_n, "<%s>: ", value);
        }
        return;
    }
    if (value[0]) {
        snprintf(out, out_n, "%s <%s>: ", suffix, value);
    } else if (suffix[0]) {
        snprintf(out, out_n, "%s", suffix);
    }
}

static int history_blocked(const UcadShell *shell)
{
    return shell->draw_mode != UCAD_DRAW_NONE || shell->pick_phase != UCAD_PICK_NONE || shell->close_phase ||
           shell->layer_delete_phase || shell->label_phase || shell->units_phase || shell->layer_edit ||
           shell->units_edit || shell->hatch_edit || shell->text_phase != 0 || shell->text_edit ||
           shell->line_edit || shell->dims_edit || shell->file_edit || shell->file_phase;
}

static int history_cap(const UcadShell *shell)
{
    int limit = shell->history_limit;
    if (limit < 1) {
        limit = 1;
    }
    if (limit > UCAD_HISTORY_MAX) {
        limit = UCAD_HISTORY_MAX;
    }
    return limit;
}

static void history_show(UcadShell *shell, const char *line)
{
    snprintf(shell->command, sizeof shell->command, "%s", line ? line : "");
    shell->command_len = (int)strlen(shell->command);
    shell->caret = shell->command_len;
    shell->command_open = 1;
}

static void history_save_draft(UcadShell *shell)
{
    memcpy(shell->history_draft, shell->command, sizeof shell->history_draft);
    shell->history_draft[sizeof shell->history_draft - 1] = 0;
    shell->history_draft_len = shell->command_len;
    if (shell->history_draft_len < 0) {
        shell->history_draft_len = 0;
    }
    if (shell->history_draft_len >= (int)sizeof shell->history_draft) {
        shell->history_draft_len = (int)sizeof shell->history_draft - 1;
    }
    shell->history_draft_caret = shell->caret;
    if (shell->history_draft_caret < 0) {
        shell->history_draft_caret = 0;
    }
    if (shell->history_draft_caret > shell->history_draft_len) {
        shell->history_draft_caret = shell->history_draft_len;
    }
    shell->history_draft_open = shell->command_open;
}

static void history_restore_draft(UcadShell *shell)
{
    memcpy(shell->command, shell->history_draft, sizeof shell->command);
    shell->command[sizeof shell->command - 1] = 0;
    shell->command_len = shell->history_draft_len;
    shell->caret = shell->history_draft_caret;
    shell->command_open = shell->history_draft_open;
    shell->history_browse = -1;
}

static void history_trim(UcadShell *shell)
{
    int cap = history_cap(shell);
    if (shell->history_count <= cap) {
        return;
    }
    int drop = shell->history_count - cap;
    memmove(shell->history[0], shell->history[drop],
            (size_t)(shell->history_count - drop) * sizeof shell->history[0]);
    shell->history_count -= drop;
    if (shell->history_browse >= drop) {
        shell->history_browse -= drop;
    } else if (shell->history_browse >= 0) {
        shell->history_browse = 0;
    }
}

static int recall_history(UcadShell *shell, int older)
{
    if (!shell || history_blocked(shell)) {
        return UCAD_SHELL_IGNORED;
    }
    history_trim(shell);
    if (older) {
        if (shell->history_count <= 0) {
            return UCAD_SHELL_IGNORED;
        }
        int index = shell->history_browse;
        if (index < 0) {
            history_save_draft(shell);
            index = shell->history_count;
        }
        if (index <= 0) {
            return UCAD_SHELL_HANDLED;
        }
        index--;
        shell->history_browse = index;
        history_show(shell, shell->history[index]);
        return UCAD_SHELL_HANDLED;
    }
    if (shell->history_browse < 0) {
        return UCAD_SHELL_IGNORED;
    }
    int index = shell->history_browse + 1;
    if (index >= shell->history_count) {
        history_restore_draft(shell);
        return UCAD_SHELL_HANDLED;
    }
    shell->history_browse = index;
    history_show(shell, shell->history[index]);
    return UCAD_SHELL_HANDLED;
}

static void remember_history(UcadShell *shell, const char *line)
{
    if (!shell || !line || !line[0]) {
        return;
    }
    history_trim(shell);
    if (shell->history_count > 0 && strcmp(shell->history[shell->history_count - 1], line) == 0) {
        shell->history_browse = -1;
        return;
    }
    int cap = history_cap(shell);
    if (shell->history_count >= cap) {
        memmove(shell->history[0], shell->history[1], (size_t)(shell->history_count - 1) * sizeof shell->history[0]);
        shell->history_count--;
    }
    snprintf(shell->history[shell->history_count], sizeof shell->history[0], "%s", line);
    shell->history_count++;
    shell->history_browse = -1;
}

int ucad_shell_key(UcadShell *shell, int key, int pressed)
{
    if (!pressed) {
        return UCAD_SHELL_IGNORED;
    }
    if ((key == UCAD_KEY_UP || key == UCAD_KEY_DOWN) && recall_history(shell, key == UCAD_KEY_UP) == UCAD_SHELL_HANDLED) {
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_SPACE) {
        if (!shell->command_open) {
            return UCAD_SHELL_IGNORED;
        }
        if (shell->draw_mode != UCAD_DRAW_NONE || shell->pick_phase != UCAD_PICK_NONE) {
            return UCAD_SHELL_SUBMIT;
        }
        insert_char(shell, ' ');
        return UCAD_SHELL_HANDLED;
    }
    if (!shell->command_open) {
        if (key == UCAD_KEY_RETURN && shell->draw_mode == UCAD_DRAW_NONE) {
            if (shell->label_phase != 0 || shell->text_phase != 0) {
                shell->label_phase = 0;
                shell->label_line = -1;
                shell->label_drag = 0;
                shell->text_phase = 0;
                shell->text_fit = 0;
                shell->text_count = 0;
                shell->text_body_len = 0;
                shell->text_body[0] = 0;
                ucad_osnap_drop_point(shell);
                snprintf(shell->status, sizeof shell->status, "*Cancel*");
                return UCAD_SHELL_HANDLED;
            }
            if (shell->pick_phase != UCAD_PICK_NONE) {
                return UCAD_SHELL_SUBMIT;
            }
            if (shell->last_len > 0) {
                memcpy(shell->command, shell->last_command, sizeof shell->command);
                shell->command_len = shell->last_len;
                if (shell->command_len >= (int)sizeof shell->command) {
                    shell->command_len = (int)sizeof shell->command - 1;
                }
                shell->command[shell->command_len] = 0;
                shell->caret = shell->command_len;
                return UCAD_SHELL_SUBMIT;
            }
        }
        if (key == UCAD_KEY_ESCAPE &&
            (shell->label_phase != 0 || shell->label_entity >= 0 || shell->label_drag ||
             shell->text_phase != 0 || shell->pick_phase != UCAD_PICK_NONE || shell->sel_down ||
             shell->file_phase)) {
            shell->file_phase = 0;
            shell->label_phase = 0;
            shell->label_line = -1;
            shell->label_drag = 0;
            shell->label_entity = -1;
            shell->text_phase = 0;
            shell->text_fit = 0;
            shell->text_count = 0;
            shell->text_body_len = 0;
            shell->text_body[0] = 0;
            clear_fillet_session(shell);
            clear_copy_undo(shell);
            shell->trim_all = 0;
            shell->trim_done = 0;
            shell->rotate_copy = 0;
            shell->rotate_ref = 0.0;
            shell->dim_lock = -1;
            shell->dim_radial = 0;
            shell->dim_angle = 0.0;
            shell->dim_text[0] = 0;
            shell->pick_phase = UCAD_PICK_NONE;
            shell->pick_line = -1;
            shell->sel_down = 0;
            shell->sel_dragging = 0;
            ucad_osnap_drop_point(shell);
            shell->history_browse = -1;
            snprintf(shell->status, sizeof shell->status, "*Cancel*");
            return UCAD_SHELL_HANDLED;
        }
        return UCAD_SHELL_IGNORED;
    }
    if (key == UCAD_KEY_ESCAPE) {
        int cancel = shell->draw_mode != UCAD_DRAW_NONE || shell->close_phase != 0 ||
                     shell->layer_delete_phase != 0 || shell->label_phase != 0 || shell->label_entity >= 0 ||
                     shell->units_phase != 0 || shell->pick_phase != UCAD_PICK_NONE || shell->text_phase != 0 ||
                     shell->file_phase != 0;
        shell->close_phase = 0;
        shell->file_phase = 0;
        shell->quitting = 0;
        shell->layer_delete_phase = 0;
        shell->units_phase = 0;
        shell->label_phase = 0;
        shell->label_line = -1;
        shell->label_drag = 0;
        shell->label_entity = -1;
        shell->text_phase = 0;
        shell->text_fit = 0;
        shell->text_count = 0;
        shell->text_body_len = 0;
        shell->text_body[0] = 0;
        clear_fillet_session(shell);
        clear_copy_undo(shell);
        shell->trim_all = 0;
        shell->trim_done = 0;
        shell->rotate_copy = 0;
        shell->rotate_ref = 0.0;
        shell->dim_lock = -1;
        shell->dim_radial = 0;
        shell->dim_angle = 0.0;
        shell->dim_text[0] = 0;
        shell->pick_phase = UCAD_PICK_NONE;
        shell->pick_line = -1;
        shell->sel_down = 0;
        shell->sel_dragging = 0;
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        shell->draw_mode = UCAD_DRAW_NONE;
        shell->draw_points = 0;
        ucad_osnap_drop_point(shell);
        shell->history_browse = -1;
        snprintf(shell->status, sizeof shell->status, "%s", cancel ? "*Cancel*" : "Ready");
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_RETURN) {
        return UCAD_SHELL_SUBMIT;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->caret > 0) {
            int caret = shell->caret;
            memmove(shell->command + caret - 1, shell->command + caret,
                    (size_t)(shell->command_len - caret + 1));
            shell->caret = caret - 1;
            shell->command_len--;
        }
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_LEFT && shell->caret > 0) {
        shell->caret--;
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_RIGHT && shell->caret < shell->command_len) {
        shell->caret++;
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_TAB) {
        if (shell->close_phase || shell->layer_delete_phase || shell->label_phase || shell->units_phase ||
            shell->draw_mode != UCAD_DRAW_NONE || shell->pick_phase != UCAD_PICK_NONE || shell->text_phase != 0) {
            return UCAD_SHELL_HANDLED;
        }
        if (shell->caret != shell->command_len) {
            return UCAD_SHELL_HANDLED;
        }
        int exact = 0;
        int has_space = 0;
        int has_argument = 0;
        const char *name = completion_name(shell, &exact, &has_space, &has_argument);
        if (!name || has_argument || (exact && has_space)) {
            return UCAD_SHELL_HANDLED;
        }
        snprintf(shell->command, sizeof shell->command, "%s ", name);
        shell->command_len = (int)strlen(shell->command);
        shell->caret = shell->command_len;
        return UCAD_SHELL_HANDLED;
    }
    return UCAD_SHELL_IGNORED;
}

static void command_argument(const char *command, char *out, size_t out_n)
{
    const char *text = command ? command : "";
    while (*text == ' ') {
        text++;
    }
    while (*text && *text != ' ') {
        text++;
    }
    while (*text == ' ') {
        text++;
    }
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) {
        len--;
    }
    if (len >= 2 && ((text[0] == '"' && text[len - 1] == '"') || (text[0] == '\'' && text[len - 1] == '\''))) {
        text++;
        len -= 2;
    }
    if (out_n == 0) {
        return;
    }
    if (len >= out_n) {
        len = out_n - 1;
    }
    memcpy(out, text, len);
    out[len] = 0;
}

static int tokenize(char *text, char **argv, int max_args)
{
    int count = 0;
    while (*text && count < max_args) {
        while (*text == ' ') {
            text++;
        }
        if (*text == 0) {
            break;
        }
        argv[count++] = text;
        while (*text && *text != ' ') {
            text++;
        }
        if (*text) {
            *text++ = 0;
        }
    }
    return count;
}

static const double k_pi = 3.141592653589793;

static int same_word(const char *token, const char *word)
{
    while (*word) {
        if (tolower((unsigned char)*token) != (unsigned char)*word) {
            return 0;
        }
        token++;
        word++;
    }
    return *token == 0;
}

static int take_token(const char *text, char *out, size_t out_n, const char **next)
{
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    if (*text == 0) {
        *next = text;
        return 0;
    }
    const char *start = text;
    while (*text && *text != ' ' && *text != '\t') {
        text++;
    }
    size_t n = (size_t)(text - start);
    if (n + 1 > out_n) {
        *next = text;
        return -1;
    }
    memcpy(out, start, n);
    out[n] = 0;
    *next = text;
    return 1;
}

static const char *point_fail(int got)
{
    if (got == -2) {
        return "Drawing unit is unitless";
    }
    if (got < 0) {
        return "No previous point.";
    }
    return NULL;
}

/* A bare number on a dimension prompt is not a distance. +2" and 45mm are. */
static int marked_length(const char *token)
{
    const char *p = token ? token : "";
    if (*p == '+' || *p == '@') {
        return 1;
    }
    char *end = NULL;
    strtod(p, &end);
    return end != p && *end != 0;
}

/* 1 when the whole token is one length. @ is allowed. A comma or an angle is not. */
static int direct_length(const UcadDrawing *drawing, const char *token, double *value)
{
    const char *p = token ? token : "";
    if (*p == '@') {
        p++;
    }
    const char *end = NULL;
    int got = ucad_parse_measure(drawing, p, value, &end, NULL, 0);
    if (got == 0 || !end || *end != 0) {
        return 0;
    }
    if (got < 0) {
        return -1;
    }
    return 1;
}

static double wrap_pi(double angle)
{
    const double turn = 2.0 * k_pi;
    while (angle > k_pi) {
        angle -= turn;
    }
    while (angle < -k_pi) {
        angle += turn;
    }
    return angle;
}

/* Radians folded into [0, 2pi). */
static double wrap_pos(double angle)
{
    const double turn = 2.0 * k_pi;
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

/* Inside this cone, a typed distance runs on an axis or on the last segment. */
static const double k_distance_lock = 15.0 * (3.141592653589793 / 180.0);

static double lock_distance_angle(const UcadShell *shell, double ang)
{
    double best = ang;
    double best_d = k_distance_lock + 1.0;
    for (int i = 0; i < 4; i++) {
        double axis = (double)i * (k_pi / 2.0);
        double d = fabs(wrap_pi(ang - axis));
        if (d <= k_distance_lock && d < best_d) {
            best = axis;
            best_d = d;
        }
    }
    if (shell->draw_mode == UCAD_DRAW_LINE && shell->travel_valid) {
        double len = hypot(shell->travel_x, shell->travel_y);
        if (len > 1e-12) {
            double travel = atan2(shell->travel_y, shell->travel_x);
            double forward = fabs(wrap_pi(ang - travel));
            double back = fabs(wrap_pi(ang - (travel + k_pi)));
            if (forward <= k_distance_lock && forward < best_d) {
                best = travel;
                best_d = forward;
            }
            if (back <= k_distance_lock && back < best_d) {
                best = travel + k_pi;
            }
        }
    }
    return best;
}

static int place_distance(const UcadShell *shell, double base_x, double base_y, double dist, double *x, double *y)
{
    if (!(dist > 0.0) || !isfinite(dist)) {
        return -3;
    }
    double ang = 0.0;
    if (shell->aim_valid) {
        double dx = shell->aim_x - base_x;
        double dy = shell->aim_y - base_y;
        if (!(hypot(dx, dy) > 1e-12)) {
            return -2;
        }
        ang = lock_distance_angle(shell, atan2(dy, dx));
    }
    *x = base_x + dist * cos(ang);
    *y = base_y + dist * sin(ang);
    return 1;
}

static int point_from_token(const UcadDrawing *drawing, const char *token, int have_last, double last_x,
                            double last_y, double *x, double *y)
{
    const char *p = token ? token : "";
    int relative = 0;
    if (*p == '@') {
        relative = 1;
        p++;
    }
    const char *end = NULL;
    double a = 0.0;
    int ma = ucad_parse_measure(drawing, p, &a, &end, NULL, 0);
    if (ma < 0) {
        /* A bare length is not a point. The distance path reports a unitless suffix. */
        if (end && (*end == ',' || *end == '<')) {
            return -2;
        }
        return 0;
    }
    if (ma == 0 || !end) {
        return 0;
    }
    p = end;
    double b = 0.0;
    int polar = 0;
    if (*p == ',') {
        p++;
        int mb = ucad_parse_measure(drawing, p, &b, &end, NULL, 0);
        if (mb < 0) {
            return -2;
        }
        if (mb == 0 || !end) {
            return 0;
        }
        p = end;
        if (*p == ',') {
            p++;
            double z = 0.0;
            int mz = ucad_parse_measure(drawing, p, &z, &end, NULL, 0);
            if (mz < 0) {
                return -2;
            }
            if (mz == 0 || !end || !isfinite(z)) {
                return 0;
            }
            p = end;
        }
    } else if (*p == '<') {
        polar = 1;
        p++;
        char *stop = NULL;
        b = strtod(p, &stop);
        if (stop == p) {
            return 0;
        }
        p = stop;
    } else {
        return 0;
    }
    if (*p != 0 || !isfinite(a) || !isfinite(b)) {
        return 0;
    }
    double px = a;
    double py = b;
    if (polar) {
        double rad = b * (k_pi / 180.0);
        px = a * cos(rad);
        py = a * sin(rad);
    }
    if (relative) {
        if (!have_last) {
            return -1;
        }
        *x = last_x + px;
        *y = last_y + py;
    } else {
        *x = px;
        *y = py;
    }
    if (!isfinite(*x) || !isfinite(*y)) {
        return 0;
    }
    return 1;
}

static void remember_point(UcadShell *shell, double x, double y)
{
    shell->have_last = 1;
    shell->last_x = x;
    shell->last_y = y;
}

static void begin_draw(UcadShell *shell, const UcadDrawing *drawing, int mode)
{
    shell->draw_mode = mode;
    shell->draw_points = 0;
    shell->circle_kind = UCAD_CIRCLE_CENTER;
    ucad_osnap_drop_point(shell);
    shell->draw_anchor = drawing->ent_count;
    shell->aim_valid = 0;
    shell->travel_valid = 0;
    shell->saved_have_last = shell->have_last;
    shell->saved_last_x = shell->last_x;
    shell->saved_last_y = shell->last_y;
}

static void reopen_draw(UcadShell *shell, const char *status)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static void end_draw(UcadShell *shell, const char *status)
{
    shell->draw_mode = UCAD_DRAW_NONE;
    shell->draw_points = 0;
    shell->aim_valid = 0;
    shell->travel_valid = 0;
    ucad_osnap_drop_point(shell);
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static const char *osnap_prompt(int mode)
{
    switch (mode) {
    case UCAD_OSNAP_END:
        return "Endpoint of";
    case UCAD_OSNAP_MID:
        return "Midpoint of";
    case UCAD_OSNAP_CEN:
        return "Center of";
    case UCAD_OSNAP_NOD:
        return "Node of";
    case UCAD_OSNAP_QUA:
        return "Quadrant of";
    case UCAD_OSNAP_INT:
        return "Intersection of";
    case UCAD_OSNAP_PER:
        return "Perpendicular to";
    case UCAD_OSNAP_NEA:
        return "Nearest to";
    case UCAD_OSNAP_GCE:
        return "Geometric center of";
    case UCAD_OSNAP_TAN:
        return "Tangent to";
    case UCAD_OSNAP_PAR:
        return "Parallel to";
    default:
        return NULL;
    }
}

static int osnap_keyword(const char *token)
{
    if (same_word(token, "end") || same_word(token, "endpoint")) {
        return UCAD_OSNAP_END;
    }
    if (same_word(token, "mid") || same_word(token, "midpoint")) {
        return UCAD_OSNAP_MID;
    }
    if (same_word(token, "cen") || same_word(token, "center")) {
        return UCAD_OSNAP_CEN;
    }
    if (same_word(token, "nod") || same_word(token, "node")) {
        return UCAD_OSNAP_NOD;
    }
    if (same_word(token, "qua") || same_word(token, "quadrant")) {
        return UCAD_OSNAP_QUA;
    }
    if (same_word(token, "int") || same_word(token, "intersection")) {
        return UCAD_OSNAP_INT;
    }
    if (same_word(token, "per") || same_word(token, "perp") || same_word(token, "perpendicular")) {
        return UCAD_OSNAP_PER;
    }
    if (same_word(token, "nea") || same_word(token, "nearest")) {
        return UCAD_OSNAP_NEA;
    }
    if (same_word(token, "gce") || same_word(token, "geometric")) {
        return UCAD_OSNAP_GCE;
    }
    if (same_word(token, "tan") || same_word(token, "tangent")) {
        return UCAD_OSNAP_TAN;
    }
    if (same_word(token, "par") || same_word(token, "parallel")) {
        return UCAD_OSNAP_PAR;
    }
    if (same_word(token, "non") || same_word(token, "none")) {
        return UCAD_OSNAP_NONE;
    }
    return 0;
}

static const char *draw_prompt(const UcadShell *shell)
{
    const char *of = osnap_prompt(shell->osnap_override);
    if (of) {
        return of;
    }
    if (shell->draw_mode == UCAD_DRAW_ARC) {
        if (shell->circle_kind == UCAD_ARC_SCA) {
            return "Specify included angle:";
        }
        if (shell->circle_kind == UCAD_ARC_CSE) {
            if (shell->draw_points <= 0) {
                return "Specify center point of arc:";
            }
            if (shell->draw_points == 1) {
                return "Specify start point of arc:";
            }
            return "Specify end point of arc or [Angle]:";
        }
        if (shell->circle_kind == UCAD_ARC_SCE) {
            if (shell->draw_points <= 1) {
                return "Specify center point of arc:";
            }
            return "Specify end point of arc or [Angle]:";
        }
        if (shell->draw_points <= 0) {
            return "Specify start point of arc or [Center]:";
        }
        if (shell->draw_points == 1) {
            return "Specify second point of arc or [Center]:";
        }
        return "Specify end point of arc:";
    }
    if (shell->draw_mode == UCAD_DRAW_CIRCLE) {
        static char buf[192];
        char shown[64];
        int have = shell->circle_radius > 0.0;
        if (have) {
            snprintf(shown, sizeof shown, "%.6g", shell->circle_kind == UCAD_CIRCLE_DIAMETER ? shell->circle_radius * 2.0
                                                                                            : shell->circle_radius);
        }
        if (shell->circle_kind == UCAD_CIRCLE_2P) {
            return shell->draw_points <= 0 ? "Specify first end point of circle's diameter:"
                                           : "Specify second end point of circle's diameter:";
        }
        if (shell->circle_kind == UCAD_CIRCLE_3P) {
            if (shell->draw_points <= 0) {
                return "Specify first point on circle:";
            }
            if (shell->draw_points == 1) {
                return "Specify second point on circle:";
            }
            return "Specify third point on circle:";
        }
        if (shell->circle_kind == UCAD_CIRCLE_TTR) {
            if (shell->draw_points <= 0) {
                return "Specify point on object for first tangent of circle:";
            }
            if (shell->draw_points == 1) {
                return "Specify point on object for second tangent of circle:";
            }
            if (have) {
                snprintf(buf, sizeof buf, "Specify radius of circle <%s>:", shown);
            } else {
                snprintf(buf, sizeof buf, "Specify radius of circle:");
            }
            return buf;
        }
        if (shell->circle_kind == UCAD_CIRCLE_DIAMETER) {
            if (have) {
                snprintf(buf, sizeof buf, "Specify diameter of circle <%s>:", shown);
            } else {
                snprintf(buf, sizeof buf, "Specify diameter of circle:");
            }
            return buf;
        }
        if (shell->draw_points <= 0) {
            return "Specify center point for circle or [3P/2P/Ttr (tan tan radius)]:";
        }
        if (have) {
            snprintf(buf, sizeof buf, "Specify radius of circle or [Diameter] <%s>:", shown);
        } else {
            snprintf(buf, sizeof buf, "Specify radius of circle or [Diameter]:");
        }
        return buf;
    }
    if (shell->draw_mode == UCAD_DRAW_RECT) {
        if (shell->draw_points <= 0) {
            return "Specify first corner point:";
        }
        return "Specify other corner point:";
    }
    if (shell->draw_points <= 0) {
        return "Specify first point:";
    }
    if (shell->draw_points < 3) {
        return "Specify next point or [Undo]:";
    }
    return "Specify next point or [Close/Undo]:";
}

static int accept_line_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->draw_points <= 0) {
        shell->draw_x0 = x;
        shell->draw_y0 = y;
        shell->draw_x = x;
        shell->draw_y = y;
        shell->draw_points = 1;
        remember_point(shell, x, y);
        return 1;
    }
    if (!ucad_drawing_add_line(drawing, shell->draw_x, shell->draw_y, x, y)) {
        return 0;
    }
    shell->travel_x = x - shell->draw_x;
    shell->travel_y = y - shell->draw_y;
    shell->travel_valid = 1;
    shell->draw_x = x;
    shell->draw_y = y;
    shell->draw_points++;
    remember_point(shell, x, y);
    return 1;
}

static int accept_rect_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->draw_points <= 0) {
        shell->draw_x0 = x;
        shell->draw_y0 = y;
        shell->draw_x = x;
        shell->draw_y = y;
        shell->draw_points = 1;
        remember_point(shell, x, y);
        return 1;
    }
    if (!ucad_drawing_add_rect(drawing, shell->draw_x0, shell->draw_y0, x, y)) {
        return 0;
    }
    remember_point(shell, x, y);
    end_draw(shell, "Rectangle");
    return 1;
}

static int undo_line(UcadShell *shell, UcadDrawing *drawing)
{
    if (shell->draw_points <= 0) {
        reopen_draw(shell, "Nothing to undo.");
        return 0;
    }
    shell->travel_valid = 0;
    if (shell->draw_points == 1) {
        shell->draw_points = 0;
        shell->have_last = shell->saved_have_last;
        shell->last_x = shell->saved_last_x;
        shell->last_y = shell->saved_last_y;
        return 1;
    }
    if (!drawing || drawing->ent_count <= shell->draw_anchor) {
        reopen_draw(shell, "Nothing to undo.");
        return 0;
    }
    double x = 0.0;
    double y = 0.0;
    if (!ucad_drawing_pop_line(drawing, &x, &y)) {
        reopen_draw(shell, "Nothing to undo.");
        return 0;
    }
    shell->draw_points--;
    shell->draw_x = x;
    shell->draw_y = y;
    remember_point(shell, x, y);
    if (shell->draw_points == 1) {
        shell->draw_x = shell->draw_x0;
        shell->draw_y = shell->draw_y0;
        remember_point(shell, shell->draw_x0, shell->draw_y0);
    }
    return 1;
}

static int close_line(UcadShell *shell, UcadDrawing *drawing)
{
    if (shell->draw_points < 3) {
        reopen_draw(shell, "Point or option keyword required.");
        return 0;
    }
    if (!ucad_drawing_add_line(drawing, shell->draw_x, shell->draw_y, shell->draw_x0, shell->draw_y0)) {
        reopen_draw(shell, "Out of memory");
        return 0;
    }
    remember_point(shell, shell->draw_x0, shell->draw_y0);
    end_draw(shell, "Line");
    return 0;
}

static int circle_keyword(UcadShell *shell, const char *token)
{
    if (shell->draw_mode != UCAD_DRAW_CIRCLE) {
        return 0;
    }
    if (shell->circle_kind == UCAD_CIRCLE_CENTER && shell->draw_points <= 0) {
        if (same_word(token, "3p")) {
            shell->circle_kind = UCAD_CIRCLE_3P;
            return 1;
        }
        if (same_word(token, "2p")) {
            shell->circle_kind = UCAD_CIRCLE_2P;
            return 1;
        }
        if (same_word(token, "t") || same_word(token, "tt") || same_word(token, "ttr")) {
            shell->circle_kind = UCAD_CIRCLE_TTR;
            return 1;
        }
    }
    if (shell->circle_kind == UCAD_CIRCLE_CENTER && shell->draw_points >= 1 &&
        (same_word(token, "d") || same_word(token, "diameter"))) {
        shell->circle_kind = UCAD_CIRCLE_DIAMETER;
        return 1;
    }
    return 0;
}

static int circle_number(const char *token, double *value)
{
    char *end = NULL;
    double number = 0.0;
    if (!token || !token[0]) {
        return 0;
    }
    number = strtod(token, &end);
    if (end == token || *end != 0 || !isfinite(number)) {
        return 0;
    }
    *value = number;
    return 1;
}

static int circle_wants_number(const UcadShell *shell)
{
    if (shell->draw_mode != UCAD_DRAW_CIRCLE) {
        return 0;
    }
    if (shell->circle_kind == UCAD_CIRCLE_TTR) {
        return shell->draw_points >= 2;
    }
    if (shell->circle_kind == UCAD_CIRCLE_CENTER || shell->circle_kind == UCAD_CIRCLE_DIAMETER) {
        return shell->draw_points >= 1;
    }
    return 0;
}

static int finish_circle(UcadShell *shell, UcadDrawing *drawing, double cx, double cy, double radius)
{
    if (!(radius > 0.0) || !isfinite(radius) || !isfinite(cx) || !isfinite(cy)) {
        reopen_draw(shell, "Value must be positive and nonzero.");
        return 0;
    }
    if (!ucad_drawing_add_circle(drawing, cx, cy, radius)) {
        reopen_draw(shell, "Out of memory");
        return 0;
    }
    shell->circle_radius = radius;
    remember_point(shell, cx, cy);
    end_draw(shell, "Circle");
    return 1;
}

static int finish_ttr(UcadShell *shell, UcadDrawing *drawing, double radius, double pad)
{
    double cx = 0.0;
    double cy = 0.0;
    int got = 0;
    if (!(radius > 0.0) || !isfinite(radius)) {
        reopen_draw(shell, "Value must be positive and nonzero.");
        return 0;
    }
    got = ucad_circle_tangent(drawing, shell->draw_x0, shell->draw_y0, shell->draw_x, shell->draw_y, radius, pad, &cx,
                              &cy);
    if (got < 0) {
        reopen_draw(shell, "No tangent object found.");
        return 0;
    }
    if (!got) {
        reopen_draw(shell, "Circle does not exist.");
        return 0;
    }
    return finish_circle(shell, drawing, cx, cy, radius);
}

static int accept_circle_radius(UcadShell *shell, UcadDrawing *drawing, double value, double pad)
{
    double radius = shell->circle_kind == UCAD_CIRCLE_DIAMETER ? value * 0.5 : value;
    if (shell->circle_kind == UCAD_CIRCLE_TTR) {
        return finish_ttr(shell, drawing, value, pad);
    }
    return finish_circle(shell, drawing, shell->draw_x, shell->draw_y, radius);
}

static void remember_construction(UcadShell *shell, double x, double y)
{
    shell->draw_x = x;
    shell->draw_y = y;
    remember_point(shell, x, y);
}

static int accept_circle_point(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    if (shell->circle_kind == UCAD_CIRCLE_2P) {
        double dx = 0.0;
        double dy = 0.0;
        if (shell->draw_points <= 0) {
            shell->draw_x0 = x;
            shell->draw_y0 = y;
            shell->draw_points = 1;
            remember_construction(shell, x, y);
            return 1;
        }
        dx = x - shell->draw_x0;
        dy = y - shell->draw_y0;
        if (!(hypot(dx, dy) > 0.0)) {
            reopen_draw(shell, "Circle does not exist.");
            return 0;
        }
        return finish_circle(shell, drawing, (shell->draw_x0 + x) * 0.5, (shell->draw_y0 + y) * 0.5,
                             hypot(dx, dy) * 0.5);
    }
    if (shell->circle_kind == UCAD_CIRCLE_3P) {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        if (shell->draw_points <= 0) {
            shell->draw_x0 = x;
            shell->draw_y0 = y;
            shell->draw_points = 1;
            remember_construction(shell, x, y);
            return 1;
        }
        if (shell->draw_points == 1) {
            shell->circle_x = x;
            shell->circle_y = y;
            shell->draw_points = 2;
            remember_construction(shell, x, y);
            return 1;
        }
        if (!ucad_circle_through(shell->draw_x0, shell->draw_y0, shell->circle_x, shell->circle_y, x, y, &cx, &cy,
                                 &radius)) {
            reopen_draw(shell, "Circle does not exist.");
            return 0;
        }
        return finish_circle(shell, drawing, cx, cy, radius);
    }
    if (shell->circle_kind == UCAD_CIRCLE_TTR) {
        if (shell->draw_points <= 0) {
            shell->draw_x0 = x;
            shell->draw_y0 = y;
            shell->draw_points = 1;
            remember_construction(shell, x, y);
            return 1;
        }
        if (shell->draw_points == 1) {
            shell->draw_points = 2;
            remember_construction(shell, x, y);
            return 1;
        }
        return finish_ttr(shell, drawing, hypot(x - shell->draw_x, y - shell->draw_y), pad);
    }
    if (shell->draw_points <= 0) {
        shell->draw_x0 = x;
        shell->draw_y0 = y;
        shell->draw_points = 1;
        remember_construction(shell, x, y);
        return 1;
    }
    {
        double dist = hypot(x - shell->draw_x, y - shell->draw_y);
        if (shell->circle_kind == UCAD_CIRCLE_DIAMETER) {
            dist *= 0.5;
        }
        return finish_circle(shell, drawing, shell->draw_x, shell->draw_y, dist);
    }
}

static int points_separated(double x0, double y0, double x1, double y1)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    return dx * dx + dy * dy > 1.0e-18;
}

static int finish_arc(UcadShell *shell, UcadDrawing *drawing, double cx, double cy, double radius,
                      double start_deg, double end_deg)
{
    if (!ucad_drawing_add_arc(drawing, cx, cy, radius, start_deg, end_deg)) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    double end_rad = end_deg * (k_pi / 180.0);
    remember_point(shell, cx + cos(end_rad) * radius, cy + sin(end_rad) * radius);
    end_draw(shell, "Arc");
    return 1;
}

/* CCW from the start point to the end point, at the radius of the start. */
static int arc_from_center(UcadShell *shell, UcadDrawing *drawing, double cx, double cy, double sx, double sy,
                           double ex, double ey)
{
    double radius = hypot(sx - cx, sy - cy);
    if (!(radius > 0.0) || !points_separated(cx, cy, ex, ey)) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    double a0 = atan2(sy - cy, sx - cx);
    double a1 = atan2(ey - cy, ex - cx);
    if (!(wrap_pos(a1 - a0) > 1.0e-8)) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    return finish_arc(shell, drawing, cx, cy, radius, a0 * (180.0 / k_pi), a1 * (180.0 / k_pi));
}

static int accept_arc_angle(UcadShell *shell, UcadDrawing *drawing, double angle)
{
    double turns = fmod(angle, 360.0);
    if (turns < 0.0) {
        turns += 360.0;
    }
    if (!(turns > 1.0e-6) || turns > 360.0 - 1.0e-6) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    double cx = shell->circle_x;
    double cy = shell->circle_y;
    double radius = hypot(shell->draw_x0 - cx, shell->draw_y0 - cy);
    double a0 = atan2(shell->draw_y0 - cy, shell->draw_x0 - cx) * (180.0 / k_pi);
    if (angle > 0.0) {
        return finish_arc(shell, drawing, cx, cy, radius, a0, a0 + angle);
    }
    return finish_arc(shell, drawing, cx, cy, radius, a0 + angle, a0);
}

static int accept_arc_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->circle_kind == UCAD_ARC_SCA) {
        reopen_draw(shell, "Point or option keyword required.");
        return 0;
    }
    if (shell->circle_kind == UCAD_ARC_CSE) {
        if (shell->draw_points <= 0) {
            shell->draw_x0 = x;
            shell->draw_y0 = y;
            shell->draw_points = 1;
            remember_construction(shell, x, y);
            return 1;
        }
        if (shell->draw_points == 1) {
            shell->circle_x = x;
            shell->circle_y = y;
            shell->draw_points = 2;
            remember_construction(shell, x, y);
            return 1;
        }
        return arc_from_center(shell, drawing, shell->draw_x0, shell->draw_y0, shell->circle_x, shell->circle_y, x, y);
    }
    if (shell->circle_kind == UCAD_ARC_SCE) {
        if (shell->draw_points <= 1) {
            shell->circle_x = x;
            shell->circle_y = y;
            shell->draw_points = 2;
            remember_construction(shell, x, y);
            return 1;
        }
        return arc_from_center(shell, drawing, shell->circle_x, shell->circle_y, shell->draw_x0, shell->draw_y0, x, y);
    }
    if (shell->draw_points <= 0) {
        shell->draw_x0 = x;
        shell->draw_y0 = y;
        shell->draw_points = 1;
        remember_construction(shell, x, y);
        return 1;
    }
    if (shell->draw_points == 1) {
        shell->circle_x = x;
        shell->circle_y = y;
        shell->draw_points = 2;
        remember_construction(shell, x, y);
        return 1;
    }
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    if (!ucad_circle_through(shell->draw_x0, shell->draw_y0, shell->circle_x, shell->circle_y, x, y, &cx, &cy,
                             &radius)) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    double a0 = atan2(shell->draw_y0 - cy, shell->draw_x0 - cx);
    double amid = atan2(shell->circle_y - cy, shell->circle_x - cx);
    double a2 = atan2(y - cy, x - cx);
    double to_mid = wrap_pos(amid - a0);
    double to_end = wrap_pos(a2 - a0);
    if (!(to_end > 1.0e-8)) {
        reopen_draw(shell, "Arc does not exist.");
        return 0;
    }
    double start = a0;
    double end = a2;
    if (to_mid > to_end) {
        start = a2;
        end = a0;
    }
    return finish_arc(shell, drawing, cx, cy, radius, start * (180.0 / k_pi), end * (180.0 / k_pi));
}

/* Center on the first 3P prompt is center-start-end. On the second it is start-center-end.
   Angle, once both are known, stores a negative sweep as the counterclockwise arc. */
static int arc_keyword(UcadShell *shell, const char *token)
{
    if (shell->draw_mode != UCAD_DRAW_ARC) {
        return 0;
    }
    if (shell->circle_kind == UCAD_ARC_3P && shell->draw_points <= 0 &&
        (same_word(token, "c") || same_word(token, "center"))) {
        shell->circle_kind = UCAD_ARC_CSE;
        return 1;
    }
    if (shell->circle_kind == UCAD_ARC_3P && shell->draw_points == 1 &&
        (same_word(token, "c") || same_word(token, "center"))) {
        shell->circle_kind = UCAD_ARC_SCE;
        return 1;
    }
    if ((shell->circle_kind == UCAD_ARC_CSE || shell->circle_kind == UCAD_ARC_SCE) && shell->draw_points >= 2 &&
        (same_word(token, "a") || same_word(token, "angle"))) {
        if (shell->circle_kind == UCAD_ARC_CSE) {
            double sx = shell->circle_x;
            double sy = shell->circle_y;
            shell->circle_x = shell->draw_x0;
            shell->circle_y = shell->draw_y0;
            shell->draw_x0 = sx;
            shell->draw_y0 = sy;
            shell->draw_x = sx;
            shell->draw_y = sy;
        }
        shell->circle_kind = UCAD_ARC_SCA;
        return 1;
    }
    return 0;
}

static int handle_draw_token(UcadShell *shell, UcadDrawing *drawing, const char *token)
{
    if (shell->draw_mode == UCAD_DRAW_LINE) {
        if (same_word(token, "u") || same_word(token, "undo")) {
            return undo_line(shell, drawing);
        }
        if (same_word(token, "c") || same_word(token, "close")) {
            return close_line(shell, drawing);
        }
    }
    if (circle_keyword(shell, token)) {
        return 1;
    }
    if (arc_keyword(shell, token)) {
        return 1;
    }
    if (shell->draw_mode == UCAD_DRAW_ARC && shell->circle_kind == UCAD_ARC_SCA) {
        double angle = 0.0;
        if (!circle_number(token, &angle)) {
            reopen_draw(shell, "Point or option keyword required.");
            return 0;
        }
        return accept_arc_angle(shell, drawing, angle);
    }
    int override = osnap_keyword(token);
    if (override) {
        shell->osnap_override = override;
        return 1;
    }
    if (circle_wants_number(shell)) {
        double value = 0.0;
        int numbered = direct_length(drawing, token, &value);
        if (numbered < 0) {
            reopen_draw(shell, "Drawing unit is unitless");
            return 0;
        }
        if (numbered == 1) {
            return accept_circle_radius(shell, drawing, value, 0.0);
        }
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        reopen_draw(shell, point_fail(got));
        return 0;
    }
    if (got == 0 && shell->draw_mode == UCAD_DRAW_LINE && shell->draw_points >= 1) {
        double dist = 0.0;
        int numbered = direct_length(drawing, token, &dist);
        if (numbered < 0) {
            reopen_draw(shell, "Drawing unit is unitless");
            return 0;
        }
        if (numbered == 1) {
            int placed = place_distance(shell, shell->draw_x, shell->draw_y, dist, &x, &y);
            if (placed == -3) {
                reopen_draw(shell, "Value must be positive and nonzero.");
                return 0;
            }
            if (placed == -2) {
                reopen_draw(shell, "Points are coincident.");
                return 0;
            }
            got = 1;
        }
    }
    if (got == 0) {
        reopen_draw(shell, "Point or option keyword required.");
        return 0;
    }
    ucad_osnap_drop_point(shell);
    if (shell->draw_mode == UCAD_DRAW_CIRCLE) {
        return accept_circle_point(shell, drawing, x, y, 0.0);
    }
    if (shell->draw_mode == UCAD_DRAW_ARC) {
        return accept_arc_point(shell, drawing, x, y);
    }
    int ok = shell->draw_mode == UCAD_DRAW_RECT ? accept_rect_point(shell, drawing, x, y)
                                                : accept_line_point(shell, drawing, x, y);
    if (!ok) {
        reopen_draw(shell, "Out of memory");
        return 0;
    }
    return 1;
}

static void finish_blank_draw(UcadShell *shell, UcadDrawing *drawing)
{
    if (shell->draw_mode == UCAD_DRAW_CIRCLE && circle_wants_number(shell)) {
        if (shell->circle_radius > 0.0) {
            double value = shell->circle_kind == UCAD_CIRCLE_DIAMETER ? shell->circle_radius * 2.0
                                                                       : shell->circle_radius;
            accept_circle_radius(shell, drawing, value, 0.0);
            return;
        }
        reopen_draw(shell, "Value must be positive and nonzero.");
        return;
    }
    if (shell->draw_mode == UCAD_DRAW_LINE && shell->draw_points <= 0 && shell->have_last) {
        shell->draw_x0 = shell->last_x;
        shell->draw_y0 = shell->last_y;
        shell->draw_x = shell->last_x;
        shell->draw_y = shell->last_y;
        shell->draw_points = 1;
        reopen_draw(shell, draw_prompt(shell));
        return;
    }
    if (shell->draw_mode == UCAD_DRAW_LINE && shell->draw_points >= 2) {
        end_draw(shell, "Line");
        return;
    }
    end_draw(shell, "Ready");
}

static void settle_parallel(UcadShell *shell)
{
    int modes = 0;
    if (shell->osnap_override == UCAD_OSNAP_NONE) {
        modes = 0;
    } else if (shell->osnap_override > 0) {
        modes = shell->osnap_override;
    } else if (shell->osnap_on) {
        modes = shell->osnap_modes;
    }
    if ((modes & UCAD_OSNAP_PAR) == 0) {
        shell->osnap_par = 0;
    }
}

/* 1 when the modes changed or the command only reported them. 0 on an unknown name. */
static int apply_osnap_args(UcadShell *shell, int argc, char **argv)
{
    if (argc <= 1) {
        return 1;
    }
    int turn = -1;
    int clear = 0;
    int saw_mode = 0;
    int saw_signed = 0;
    int replace = 0;
    int op_sign[64];
    int op_bit[64];
    int nops = 0;
    char signed_text[32];
    signed_text[0] = 0;
    for (int i = 1; i < argc; i++) {
        char token[64];
        snprintf(token, sizeof token, "%s", argv[i]);
        char *cursor = token;
        while (*cursor) {
            char part[32];
            int n = 0;
            while (*cursor && *cursor != ',' && n + 1 < (int)sizeof part) {
                part[n++] = (char)tolower((unsigned char)*cursor);
                cursor++;
            }
            part[n] = 0;
            if (*cursor == ',') {
                cursor++;
            }
            if (!part[0]) {
                continue;
            }
            if (strcmp(part, "on") == 0) {
                turn = 1;
                continue;
            }
            if (strcmp(part, "off") == 0) {
                turn = 0;
                continue;
            }
            if (strcmp(part, "none") == 0 || strcmp(part, "non") == 0) {
                clear = 1;
                continue;
            }
            int sign = 0;
            const char *name = part;
            if (part[0] == '+' || part[0] == '-') {
                sign = part[0] == '+' ? 1 : -1;
                name = part + 1;
            }
            int bit = osnap_keyword(name);
            if (!bit || bit == UCAD_OSNAP_NONE) {
                snprintf(shell->status, sizeof shell->status, "Unknown osnap mode: %s", part);
                return 0;
            }
            if (sign) {
                saw_signed = 1;
                if (!signed_text[0]) {
                    snprintf(signed_text, sizeof signed_text, "%s", part);
                }
                if (nops < 64) {
                    op_sign[nops] = sign;
                    op_bit[nops] = bit;
                    nops++;
                }
            } else {
                saw_mode = 1;
                replace |= bit;
            }
        }
    }
    if (saw_mode && saw_signed) {
        snprintf(shell->status, sizeof shell->status, "Unknown osnap mode: %s", signed_text);
        return 0;
    }
    if (saw_mode) {
        shell->osnap_modes = replace;
        shell->osnap_on = turn == 0 ? 0 : 1;
    } else if (saw_signed) {
        for (int i = 0; i < nops; i++) {
            if (op_sign[i] > 0) {
                ucad_osnap_add(shell, op_bit[i]);
            } else {
                ucad_osnap_remove(shell, op_bit[i]);
            }
        }
    } else if (clear) {
        shell->osnap_modes = 0;
        shell->osnap_on = 0;
    } else if (turn == 0) {
        shell->osnap_on = 0;
    } else if (turn == 1) {
        shell->osnap_on = 1;
    }
    settle_parallel(shell);
    return 1;
}

static void report_osnap(UcadShell *shell)
{
    char value[80];
    format_osnap(shell, value, sizeof value);
    snprintf(shell->status, sizeof shell->status, "Osnap %s", value);
}

static int line_is_osnap(const char *text)
{
    char word[64];
    const char *next = NULL;
    int took = take_token(text ? text : "", word, sizeof word, &next);
    return took == 1 && (same_word(word, "osnap") || same_word(word, "os"));
}

/* 1 when this line was an osnap command. The caller keeps the current prompt. */
static int feed_osnap_line(UcadShell *shell, const char *text)
{
    char buffer[512];
    snprintf(buffer, sizeof buffer, "%s", text ? text : "");
    char *argv[8];
    int argc = tokenize(buffer, argv, 8);
    if (argc <= 0) {
        return 0;
    }
    for (char *p = argv[0]; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    if (strcmp(argv[0], "osnap") != 0 && strcmp(argv[0], "os") != 0) {
        return 0;
    }
    if (!apply_osnap_args(shell, argc, argv)) {
        return 0;
    }
    ucad_shell_show_osnap(shell);
    report_osnap(shell);
    return 1;
}

static void feed_draw(UcadShell *shell, UcadDrawing *drawing, const char *text)
{
    if (line_is_osnap(text)) {
        int ok = feed_osnap_line(shell, text);
        char kept[320];
        snprintf(kept, sizeof kept, "%s", shell->status);
        if (shell->draw_mode != UCAD_DRAW_NONE) {
            reopen_draw(shell, ok ? draw_prompt(shell) : kept);
        }
        return;
    }
    char token[256];
    const char *cursor = text ? text : "";
    int any = 0;
    while (shell->draw_mode != UCAD_DRAW_NONE) {
        int took = take_token(cursor, token, sizeof token, &cursor);
        if (took == 0) {
            break;
        }
        any = 1;
        if (took < 0) {
            reopen_draw(shell, "Point or option keyword required.");
            return;
        }
        if (!handle_draw_token(shell, drawing, token)) {
            return;
        }
    }
    if (shell->draw_mode == UCAD_DRAW_NONE) {
        return;
    }
    if (!any) {
        finish_blank_draw(shell, drawing);
        return;
    }
    reopen_draw(shell, draw_prompt(shell));
}

void ucad_shell_pick(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    if (!shell || shell->draw_mode == UCAD_DRAW_NONE) {
        return;
    }
    shell->command[0] = 0;
    shell->command_len = 0;
    shell->caret = 0;
    if (!drawing) {
        end_draw(shell, "No drawing");
        return;
    }
    if (!isfinite(x) || !isfinite(y)) {
        reopen_draw(shell, "Point or option keyword required.");
        return;
    }
    ucad_osnap_drop_point(shell);
    if (shell->draw_mode == UCAD_DRAW_ARC && shell->circle_kind == UCAD_ARC_SCA) {
        reopen_draw(shell, "Point or option keyword required.");
        return;
    }
    if (shell->draw_mode == UCAD_DRAW_CIRCLE) {
        if (!accept_circle_point(shell, drawing, x, y, pad)) {
            return;
        }
    } else if (shell->draw_mode == UCAD_DRAW_ARC) {
        if (!accept_arc_point(shell, drawing, x, y)) {
            return;
        }
    } else {
        int ok = shell->draw_mode == UCAD_DRAW_RECT ? accept_rect_point(shell, drawing, x, y)
                                                    : accept_line_point(shell, drawing, x, y);
        if (!ok) {
            reopen_draw(shell, "Out of memory");
            return;
        }
    }
    if (shell->draw_mode != UCAD_DRAW_NONE) {
        reopen_draw(shell, draw_prompt(shell));
    }
}

void ucad_shell_snap_miss(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    const char *name = "snap";
    switch (shell->osnap_override) {
    case UCAD_OSNAP_END:
        name = "endpoint";
        break;
    case UCAD_OSNAP_MID:
        name = "midpoint";
        break;
    case UCAD_OSNAP_CEN:
        name = "center";
        break;
    case UCAD_OSNAP_NOD:
        name = "node";
        break;
    case UCAD_OSNAP_QUA:
        name = "quadrant";
        break;
    case UCAD_OSNAP_INT:
        name = "intersection";
        break;
    case UCAD_OSNAP_PER:
        name = "perpendicular";
        break;
    case UCAD_OSNAP_NEA:
        name = "nearest";
        break;
    case UCAD_OSNAP_GCE:
        name = "geometric center";
        break;
    case UCAD_OSNAP_TAN:
        name = "tangent";
        break;
    case UCAD_OSNAP_PAR:
        name = "parallel";
        break;
    default:
        break;
    }
    snprintf(shell->status, sizeof shell->status, "No %s found.", name);
}

static void start_draw(UcadShell *shell, UcadDrawing *drawing, int mode, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    begin_draw(shell, drawing, mode);
    if (mode == UCAD_DRAW_ARC) {
        shell->circle_kind = UCAD_ARC_3P;
    }
    if (argument && argument[0]) {
        feed_draw(shell, drawing, argument);
    } else {
        reopen_draw(shell, draw_prompt(shell));
    }
}

static int expand_user_path(const char *input, char *out, size_t out_n)
{
    return ucad_path_expand(input, out, out_n);
}

static int path_is_dxf(const char *path)
{
    const char *base = path ? path : "";
    for (const char *scan = base; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            base = scan + 1;
        }
    }
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) {
        return 0;
    }
    const char *ext = dot + 1;
    return tolower((unsigned char)ext[0]) == 'd' && tolower((unsigned char)ext[1]) == 'x' &&
           tolower((unsigned char)ext[2]) == 'f' && ext[3] == 0;
}

static int ensure_dxf_extension(char *path, size_t path_n)
{
    if (!path || path_is_dxf(path)) {
        return path && path[0];
    }
    const char *base = path;
    for (const char *scan = path; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            base = scan + 1;
        }
    }
    const char *dot = strrchr(base, '.');
    if (dot && dot != base && dot[1] != 0) {
        return 1;
    }
    const char *add = dot && dot != base ? "dxf" : ".dxf";
    size_t len = strlen(path);
    size_t add_len = strlen(add);
    if (len + add_len >= path_n) {
        return 0;
    }
    memcpy(path + len, add, add_len + 1);
    return 1;
}

static int path_readable(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return 0;
    }
    fclose(file);
    return 1;
}

static void remember_file(UcadDrawing *drawing, const char *path)
{
    snprintf(drawing->path, sizeof drawing->path, "%s", path ? path : "");
    const char *base = drawing->path;
    for (const char *scan = drawing->path; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            base = scan + 1;
        }
    }
    snprintf(drawing->name, sizeof drawing->name, "%s", base);
}

int ucad_docs_add(UcadDocs *docs)
{
    if (!docs || docs->count >= UCAD_DOC_MAX) {
        return -1;
    }
    int index = docs->count++;
    memset(&docs->items[index], 0, sizeof docs->items[index]);
    ucad_drawing_init(&docs->items[index].drawing);
    double ppu = docs->ppu > 0.0 ? docs->ppu : (double)UCAD_REFERENCE_LOGICAL_PX;
    ucad_view_init(&docs->items[index].view, ppu);
    int number = docs->next_untitled > 0 ? docs->next_untitled : 1;
    docs->next_untitled = number + 1;
    docs->items[index].drawing.untitled = number;
    return index;
}

void ucad_docs_init(UcadDocs *docs, double ppu)
{
    if (!docs) {
        return;
    }
    memset(docs, 0, sizeof *docs);
    docs->ppu = ppu > 0.0 ? ppu : (double)UCAD_REFERENCE_LOGICAL_PX;
    docs->next_untitled = 1;
    ucad_docs_add(docs);
    docs->active = 0;
}

void ucad_docs_free(UcadDocs *docs)
{
    if (!docs) {
        return;
    }
    for (int i = 0; i < docs->count; i++) {
        ucad_drawing_free(&docs->items[i].drawing);
    }
    docs->count = 0;
    docs->active = 0;
}

void ucad_docs_close(UcadDocs *docs, int index)
{
    if (!docs || index < 0 || index >= docs->count) {
        return;
    }
    ucad_drawing_free(&docs->items[index].drawing);
    int tail = docs->count - index - 1;
    if (tail > 0) {
        memmove(&docs->items[index], &docs->items[index + 1], (size_t)tail * sizeof(UcadDoc));
    }
    docs->count--;
    memset(&docs->items[docs->count], 0, sizeof docs->items[docs->count]);
    if (docs->active > index) {
        docs->active--;
    }
    if (docs->active >= docs->count) {
        docs->active = docs->count - 1;
    }
    if (docs->active < 0) {
        docs->active = 0;
    }
    if (docs->count == 0) {
        ucad_docs_add(docs);
        docs->active = 0;
    }
}

static UcadDrawing *doc_at(UcadShell *shell, UcadDrawing *fallback, int index)
{
    if (shell && shell->docs && index >= 0 && index < shell->docs->count) {
        return &shell->docs->items[index].drawing;
    }
    if (index == 0) {
        return fallback;
    }
    return NULL;
}

static void drawing_label(const UcadDrawing *drawing, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (drawing && drawing->name[0]) {
        snprintf(out, out_n, "%s", drawing->name);
        return;
    }
    int number = drawing && drawing->untitled > 0 ? drawing->untitled : 1;
    snprintf(out, out_n, "Drawing %d", number);
}

static void ask_save(UcadShell *shell, const UcadDrawing *drawing)
{
    char label[256];
    drawing_label(drawing, label, sizeof label);
    shell->close_phase = 1;
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "Save changes to %s? [Yes/No/Cancel] <Y>", label);
}

static void ask_path(UcadShell *shell)
{
    shell->close_phase = 2;
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "Save drawing as:");
}

static void begin_close(UcadShell *shell, UcadDrawing *drawing, int index);
static void continue_quit(UcadShell *shell, UcadDrawing *drawing);

static void finish_close(UcadShell *shell, UcadDrawing *drawing, int index)
{
    int quitting = shell->quitting;
    shell->close_phase = 0;
    shell->close_index = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    if (shell->docs) {
        ucad_docs_close(shell->docs, index);
    } else if (drawing) {
        ucad_drawing_free(drawing);
        ucad_drawing_init(drawing);
        drawing->untitled = 1;
    }
    snprintf(shell->status, sizeof shell->status, "Ready");
    if (quitting) {
        UcadDrawing *next = drawing;
        if (shell->docs && shell->docs->count > 0) {
            int active = shell->docs->active;
            if (active < 0 || active >= shell->docs->count) {
                active = 0;
            }
            next = &shell->docs->items[active].drawing;
        }
        continue_quit(shell, next);
    }
}

static int save_drawing(UcadShell *shell, UcadDrawing *drawing, const char *source, int binary, int warn,
                        int *unwritten_out);

static const char *path_base(const char *path)
{
    const char *base = path ? path : "";
    for (const char *scan = base; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            base = scan + 1;
        }
    }
    return base;
}

static int ask_replace(UcadShell *shell, UcadDrawing *drawing, const char *dest, int binary, int *unwritten_out)
{
    int on_disk = 0;
    if (!ucad_dxf_is_binary(dest, &on_disk) || on_disk == (binary ? 1 : 0)) {
        return save_drawing(shell, drawing, dest, binary, 0, unwritten_out);
    }
    shell->file_phase = 1;
    shell->file_binary = binary ? 1 : 0;
    snprintf(shell->file_dest, sizeof shell->file_dest, "%s", dest ? dest : "");
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    shell->file_edit = 0;
    snprintf(shell->status, sizeof shell->status, "%s is %s. Replace it with %s? [Yes/No] <N>", path_base(dest),
             on_disk ? "binary" : "ASCII", binary ? "binary" : "ASCII");
    return 0;
}

static int save_drawing(UcadShell *shell, UcadDrawing *drawing, const char *source, int binary, int warn,
                        int *unwritten_out)
{
    if (unwritten_out) {
        *unwritten_out = 0;
    }
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return 0;
    }
    if (!source || !source[0]) {
        snprintf(shell->status, sizeof shell->status, "No file name");
        return 0;
    }
    char dest[512];
    if (!expand_user_path(source, dest, sizeof dest) || !ensure_dxf_extension(dest, sizeof dest)) {
        snprintf(shell->status, sizeof shell->status, "Cannot write %s", source);
        return 0;
    }
    if (warn) {
        return ask_replace(shell, drawing, dest, binary, unwritten_out);
    }
    char error[512];
    int unwritten = 0;
    if (!ucad_dxf_save_fmt(drawing, dest, binary, &unwritten, error, sizeof error)) {
        snprintf(shell->status, sizeof shell->status, "%s", error);
        return 0;
    }
    remember_file(drawing, dest);
    drawing->modified = 0;
    drawing->dxf_binary = binary ? 1 : 0;
    shell->file_binary = drawing->dxf_binary;
    if (unwritten_out) {
        *unwritten_out = unwritten;
    }
    if (unwritten > 0) {
        snprintf(shell->status, sizeof shell->status, "Saved %s (saving %d entities is not implemented yet)",
                 drawing->name, unwritten);
    } else {
        snprintf(shell->status, sizeof shell->status, "Saved %s", drawing->name);
    }
    return 1;
}

static int new_has_room(const UcadShell *shell, const UcadDrawing *drawing)
{
    if (shell->docs) {
        if (shell->docs->count <= 0) {
            return shell->docs->count < UCAD_DOC_MAX;
        }
        int active = shell->docs->active;
        if (active < 0 || active >= shell->docs->count) {
            active = 0;
        }
        const UcadDrawing *target = &shell->docs->items[active].drawing;
        int blank = !target->modified && !target->name[0] && ucad_drawing_model_count(target) == 0;
        if (blank) {
            return 1;
        }
        return shell->docs->count < UCAD_DOC_MAX;
    }
    return drawing != NULL;
}

/* Hands back an empty drawing. A blank active tab is reused. Any other tab stays open. */
static UcadDrawing *take_new_slot(UcadShell *shell, UcadDrawing *drawing, UcadView *view)
{
    if (shell->docs) {
        if (shell->docs->count <= 0) {
            int added = ucad_docs_add(shell->docs);
            if (added < 0) {
                snprintf(shell->status, sizeof shell->status, "Too many drawings");
                return NULL;
            }
            shell->docs->active = added;
            return &shell->docs->items[added].drawing;
        }
        int active = shell->docs->active;
        if (active < 0 || active >= shell->docs->count) {
            active = 0;
            shell->docs->active = 0;
        }
        UcadDrawing *target = &shell->docs->items[active].drawing;
        int blank = !target->modified && !target->name[0] && ucad_drawing_model_count(target) == 0;
        if (!blank) {
            int added = ucad_docs_add(shell->docs);
            if (added < 0) {
                snprintf(shell->status, sizeof shell->status, "Too many drawings");
                return NULL;
            }
            shell->docs->active = added;
            return &shell->docs->items[added].drawing;
        }
        ucad_drawing_free(target);
        ucad_drawing_init(target);
        double ppu = shell->docs->ppu > 0.0 ? shell->docs->ppu : (double)UCAD_REFERENCE_LOGICAL_PX;
        ucad_view_init(&shell->docs->items[active].view, ppu);
        return target;
    }
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return NULL;
    }
    ucad_drawing_free(drawing);
    ucad_drawing_init(drawing);
    if (view) {
        double ppu = view->pixels_per_unit > 0.0 ? view->pixels_per_unit : (double)UCAD_REFERENCE_LOGICAL_PX;
        ucad_view_init(view, ppu);
    }
    return drawing;
}

static void label_untitled(UcadDrawing *drawing)
{
    snprintf(drawing->name, sizeof drawing->name, "untitled");
    drawing->path[0] = 0;
    drawing->modified = 0;
}

static void request_exit(UcadShell *shell)
{
    shell->quitting = 0;
    shell->request_quit = 1;
    shell->close_phase = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "Ready");
}

static void continue_quit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->quitting) {
        return;
    }
    if (shell->docs) {
        for (int i = 0; i < shell->docs->count; i++) {
            if (shell->docs->items[i].drawing.modified) {
                begin_close(shell, drawing, i);
                return;
            }
        }
    } else if (drawing && drawing->modified) {
        begin_close(shell, drawing, 0);
        return;
    }
    request_exit(shell);
}

static void begin_quit(UcadShell *shell, UcadDrawing *drawing, int force)
{
    if (!shell) {
        return;
    }
    if (force) {
        request_exit(shell);
        return;
    }
    shell->request_quit = 0;
    shell->quitting = 1;
    continue_quit(shell, drawing);
}

void ucad_shell_quit(UcadShell *shell, UcadDrawing *drawing)
{
    begin_quit(shell, drawing, 0);
}

static int quit_command(const char *token, const char *argument, int *force)
{
    if (!token || !force) {
        return 0;
    }
    *force = 0;
    size_t n = strlen(token);
    if (n > 0 && token[n - 1] == '!') {
        *force = 1;
        n--;
    }
    if (n != 4 || token[0] != 'q' || token[1] != 'u' || token[2] != 'i' || token[3] != 't') {
        return 0;
    }
    if (*force || !argument || !argument[0]) {
        return 1;
    }
    char extra[32];
    if (one_word(argument, extra, sizeof extra) && (strcmp(extra, "now") == 0 || strcmp(extra, "!") == 0)) {
        *force = 1;
    }
    return 1;
}

static void begin_close(UcadShell *shell, UcadDrawing *drawing, int index)
{
    int count = shell->docs && shell->docs->count > 0 ? shell->docs->count : (drawing ? 1 : 0);
    if (count <= 0) {
        shell->quitting = 0;
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    if (index < 0 || index >= count) {
        shell->quitting = 0;
        snprintf(shell->status, sizeof shell->status, "No tab %d", index);
        return;
    }
    if (shell->docs && shell->docs->active != index && shell->docs->items[index].drawing.modified) {
        shell->draw_mode = UCAD_DRAW_NONE;
        shell->draw_points = 0;
        ucad_osnap_drop_point(shell);
        shell->docs->active = index;
    }
    UcadDrawing *target = doc_at(shell, drawing, index);
    if (!target) {
        shell->quitting = 0;
        snprintf(shell->status, sizeof shell->status, "No tab %d", index);
        return;
    }
    shell->close_index = index;
    if (target->modified) {
        ask_save(shell, target);
        return;
    }
    finish_close(shell, target, index);
}

void ucad_shell_close_tab(UcadShell *shell, UcadDrawing *drawing, int index)
{
    if (!shell) {
        return;
    }
    begin_close(shell, drawing, index);
}

static void take_line(const char *text, char *out, size_t out_n)
{
    text = text ? text : "";
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) {
        len--;
    }
    if (len >= 2 && ((text[0] == '"' && text[len - 1] == '"') || (text[0] == '\'' && text[len - 1] == '\''))) {
        text++;
        len -= 2;
    }
    if (out_n == 0) {
        return;
    }
    if (len >= out_n) {
        len = out_n - 1;
    }
    memcpy(out, text, len);
    out[len] = 0;
}

static int one_word(const char *text, char *out, size_t out_n)
{
    text = text ? text : "";
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    size_t len = 0;
    while (text[len] && text[len] != ' ' && text[len] != '\t') {
        len++;
    }
    const char *rest = text + len;
    while (*rest == ' ' || *rest == '\t') {
        rest++;
    }
    if (*rest || out_n == 0) {
        if (out_n > 0) {
            out[0] = 0;
        }
        return 0;
    }
    if (len >= out_n) {
        len = out_n - 1;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (char)tolower((unsigned char)text[i]);
    }
    out[len] = 0;
    return 1;
}

static void units_ask(UcadShell *shell, const UcadDrawing *drawing)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    int lunits = drawing && drawing->lunits >= 1 && drawing->lunits <= 5 ? drawing->lunits : 2;
    int luprec = drawing && drawing->luprec >= 0 && drawing->luprec <= 8 ? drawing->luprec : 4;
    int aunits = drawing && drawing->aunits >= 0 && drawing->aunits <= 4 ? drawing->aunits : 0;
    int auprec = drawing && drawing->auprec >= 0 && drawing->auprec <= 8 ? drawing->auprec : 0;
    char angle[32];
    ucad_units_angle_text(drawing ? drawing->angbase : 0.0, angle, sizeof angle);
    const char *clockwise = drawing && drawing->angdir ? "Y" : "N";
    if (shell->units_phase == 1) {
        snprintf(shell->status, sizeof shell->status,
                 "Linear units [1 Scientific/2 Decimal/3 Engineering/4 Architectural/5 Fractional] <%d>:", lunits);
    } else if (shell->units_phase == 2) {
        snprintf(shell->status, sizeof shell->status,
                 "Enter number of digits to right of decimal point (0 to 8) <%d>:", luprec);
    } else if (shell->units_phase == 3) {
        snprintf(shell->status, sizeof shell->status,
                 "Angular units [1 Decimal degrees/2 Deg/Min/Sec/3 Grads/4 Radians/5 Surveyor's units] <%d>:",
                 aunits + 1);
    } else if (shell->units_phase == 4) {
        snprintf(shell->status, sizeof shell->status,
                 "Enter number of fractional places for display of angles (0 to 8) <%d>:", auprec);
    } else if (shell->units_phase == 5) {
        snprintf(shell->status, sizeof shell->status, "Enter direction for angle 0 <%s>:", angle);
    } else if (shell->units_phase == 6) {
        snprintf(shell->status, sizeof shell->status, "Measure angles clockwise? [Yes/No] <%s>:", clockwise);
    }
}

static int units_parse_int(const char *text, int lo, int hi, int *out)
{
    if (!text || !text[0] || !out) {
        return 0;
    }
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (!end || end == text || *end || value < lo || value > hi) {
        return 0;
    }
    *out = (int)value;
    return 1;
}

static void units_finish(UcadShell *shell)
{
    shell->units_phase = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "Units updated");
}

static void answer_units(UcadShell *shell, UcadDrawing *drawing, const char *buffer)
{
    if (!drawing) {
        units_finish(shell);
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    char word[64];
    if (!one_word(buffer, word, sizeof word)) {
        units_ask(shell, drawing);
        return;
    }
    int phase = shell->units_phase;
    if (!word[0]) {
        if (phase >= 6) {
            units_finish(shell);
        } else {
            shell->units_phase = phase + 1;
            units_ask(shell, drawing);
        }
        return;
    }
    if (phase == 6) {
        int yes = strcmp(word, "y") == 0 || strcmp(word, "yes") == 0;
        int no = strcmp(word, "n") == 0 || strcmp(word, "no") == 0;
        if (!yes && !no) {
            units_ask(shell, drawing);
            return;
        }
        ucad_units_set_angdir(drawing, yes);
        units_finish(shell);
        return;
    }
    if (phase == 5) {
        char *end = NULL;
        double degrees = strtod(word, &end);
        if (!end || end == word || *end || !ucad_units_set_angbase_deg(drawing, degrees)) {
            units_ask(shell, drawing);
            return;
        }
        shell->units_phase = 6;
        units_ask(shell, drawing);
        return;
    }
    int value = 0;
    int ok = 0;
    if (phase == 1) {
        ok = units_parse_int(word, 1, 5, &value) && ucad_units_set_lunits(drawing, value);
    } else if (phase == 2) {
        ok = units_parse_int(word, 0, 8, &value) && ucad_units_set_luprec(drawing, value);
    } else if (phase == 3) {
        ok = units_parse_int(word, 1, 5, &value) && ucad_units_set_aunits(drawing, value - 1);
    } else if (phase == 4) {
        ok = units_parse_int(word, 0, 8, &value) && ucad_units_set_auprec(drawing, value);
    }
    if (!ok) {
        units_ask(shell, drawing);
        return;
    }
    shell->units_phase = phase + 1;
    units_ask(shell, drawing);
}

static void end_close_prompt(UcadShell *shell, const char *status)
{
    shell->quitting = 0;
    shell->close_phase = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static UcadDrawing *active_drawing(UcadShell *shell, UcadDrawing *drawing)
{
    if (shell && shell->docs && shell->docs->count > 0 && shell->docs->active >= 0 &&
        shell->docs->active < shell->docs->count) {
        return &shell->docs->items[shell->docs->active].drawing;
    }
    return drawing;
}

static void note_file_tags(UcadShell *shell, const char *path)
{
    if (!shell || !shell->file_tags[0] || !path || !path[0]) {
        return;
    }
    if (ucad_platform_set_tags(path, shell->file_tags)) {
        return;
    }
    if (strncmp(shell->status, "Saved", 5) != 0) {
        return;
    }
    const char *note = " Tags are available on macOS";
    size_t n = strlen(shell->status);
    size_t extra = strlen(note);
    if (n + extra < sizeof shell->status) {
        memcpy(shell->status + n, note, extra + 1);
    }
}

static void answer_file(UcadShell *shell, UcadDrawing *drawing, const char *buffer)
{
    UcadDrawing *target = active_drawing(shell, drawing);
    char word[32];
    int single = one_word(buffer, word, sizeof word);
    int yes = single && (strcmp(word, "y") == 0 || strcmp(word, "yes") == 0);
    int no = single && (word[0] == 0 || strcmp(word, "n") == 0 || strcmp(word, "no") == 0);
    if (no) {
        shell->file_phase = 0;
        shell->file_edit = 0;
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
        return;
    }
    if (!yes) {
        ask_replace(shell, target, shell->file_dest, shell->file_binary, NULL);
        return;
    }
    shell->file_phase = 0;
    if (!save_drawing(shell, target, shell->file_dest, shell->file_binary, 0, NULL)) {
        shell->file_edit = UCAD_FILE_SAVE;
        shell->command_open = 0;
        return;
    }
    note_file_tags(shell, shell->file_dest);
    shell->file_edit = 0;
}

static void answer_close(UcadShell *shell, UcadDrawing *drawing, const char *buffer)
{
    int index = shell->close_index;
    UcadDrawing *target = doc_at(shell, drawing, index);
    if (!target) {
        end_close_prompt(shell, "No drawing");
        return;
    }
    if (shell->close_phase == 2) {
        char path[512];
        take_line(buffer, path, sizeof path);
        if (!path[0]) {
            end_close_prompt(shell, "*Cancel*");
            return;
        }
        int unwritten = 0;
        if (!save_drawing(shell, target, path, target->dxf_binary ? 1 : 0, 0, &unwritten)) {
            shell->quitting = 0;
            shell->close_phase = 0;
            shell->command_open = 0;
            return;
        }
        char note[320];
        note[0] = 0;
        if (unwritten > 0) {
            snprintf(note, sizeof note, "%s", shell->status);
        }
        finish_close(shell, target, index);
        if (note[0] && shell->close_phase == 0) {
            snprintf(shell->status, sizeof shell->status, "%s", note);
        }
        return;
    }
    char word[32];
    int single = one_word(buffer, word, sizeof word);
    int yes = single && (word[0] == 0 || strcmp(word, "y") == 0 || strcmp(word, "yes") == 0);
    int no = single && (strcmp(word, "n") == 0 || strcmp(word, "no") == 0);
    int cancel = single && (strcmp(word, "c") == 0 || strcmp(word, "cancel") == 0);
    if (cancel) {
        end_close_prompt(shell, "*Cancel*");
        return;
    }
    if (no) {
        finish_close(shell, target, index);
        return;
    }
    if (!yes) {
        ask_save(shell, target);
        return;
    }
    if (!target->path[0]) {
        ask_path(shell);
        return;
    }
    int unwritten = 0;
    if (!save_drawing(shell, target, target->path, target->dxf_binary ? 1 : 0, 0, &unwritten)) {
        shell->quitting = 0;
        shell->close_phase = 0;
        shell->command_open = 0;
        return;
    }
    char note[320];
    note[0] = 0;
    if (unwritten > 0) {
        snprintf(note, sizeof note, "%s", shell->status);
    }
    finish_close(shell, target, index);
    if (note[0] && shell->close_phase == 0) {
        snprintf(shell->status, sizeof shell->status, "%s", note);
    }
}

static int move_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_MOVE_BASE || shell->pick_phase == UCAD_PICK_MOVE_SECOND ||
           shell->pick_phase == UCAD_PICK_MOVE_DISP;
}

static int copy_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_COPY_BASE || shell->pick_phase == UCAD_PICK_COPY_SECOND ||
           shell->pick_phase == UCAD_PICK_COPY_DISP;
}

static int mirror_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_MIRROR_FIRST || shell->pick_phase == UCAD_PICK_MIRROR_SECOND;
}

static int rotate_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_ROTATE_BASE || shell->pick_phase == UCAD_PICK_ROTATE_ANGLE ||
           shell->pick_phase == UCAD_PICK_ROTATE_REF || shell->pick_phase == UCAD_PICK_ROTATE_REF2 ||
           shell->pick_phase == UCAD_PICK_ROTATE_NEW || shell->pick_phase == UCAD_PICK_ROTATE_NEW1 ||
           shell->pick_phase == UCAD_PICK_ROTATE_NEW2;
}

static int dim_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_DIM_FIRST || shell->pick_phase == UCAD_PICK_DIM_SECOND ||
           shell->pick_phase == UCAD_PICK_DIM_PLACE || shell->pick_phase == UCAD_PICK_DIM_ANGLE ||
           shell->pick_phase == UCAD_PICK_DIM_ANGLE2 || shell->pick_phase == UCAD_PICK_DIM_RADIUS_PLACE ||
           shell->pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_VERTEX ||
           shell->pick_phase == UCAD_PICK_DIM_ANGULAR_FIRST || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_SECOND ||
           shell->pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE;
}

static int dim_feed_phase(const UcadShell *shell)
{
    return dim_point_phase(shell) || shell->pick_phase == UCAD_PICK_DIM_OBJECT ||
           shell->pick_phase == UCAD_PICK_DIM_RADIUS || shell->pick_phase == UCAD_PICK_DIM_DIAMETER ||
           shell->pick_phase == UCAD_PICK_DIM_ANGULAR || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_LINE;
}

/* The rubber-band starts at the previous point. A two-point angle starts at dim_ax.
   An angular second endpoint starts at the first endpoint. */
static void dim_from_point(const UcadShell *shell, double *x, double *y, int *second)
{
    int phase = shell->pick_phase;
    *x = shell->pick_x;
    *y = shell->pick_y;
    *second = 0;
    if (phase == UCAD_PICK_DIM_PLACE) {
        *x = shell->circle_x;
        *y = shell->circle_y;
        *second = 1;
    } else if (phase == UCAD_PICK_DIM_ANGLE2) {
        *x = shell->dim_ax;
        *y = shell->dim_ay;
        *second = 1;
    } else if (phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
        *x = shell->circle_x;
        *y = shell->circle_y;
        *second = 1;
    } else if (phase == UCAD_PICK_DIM_SECOND || phase == UCAD_PICK_DIM_RADIUS_PLACE ||
               phase == UCAD_PICK_DIM_DIAMETER_PLACE || phase == UCAD_PICK_DIM_ANGULAR_FIRST ||
               phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
        *second = 1;
    }
}

/* 1 when a white segment runs from the previous point. A two-point angle starts at circle_x. */
static int band_second(const UcadShell *shell, double *x, double *y)
{
    int phase = shell->pick_phase;
    int second = phase == UCAD_PICK_MOVE_SECOND || phase == UCAD_PICK_COPY_SECOND ||
                 phase == UCAD_PICK_MIRROR_SECOND || phase == UCAD_PICK_ROTATE_ANGLE ||
                 phase == UCAD_PICK_ROTATE_REF2 || phase == UCAD_PICK_ROTATE_NEW ||
                 phase == UCAD_PICK_ROTATE_NEW2;
    if (phase == UCAD_PICK_ROTATE_REF2 || phase == UCAD_PICK_ROTATE_NEW2) {
        *x = shell->circle_x;
        *y = shell->circle_y;
    } else {
        *x = shell->pick_x;
        *y = shell->pick_y;
    }
    return second;
}

static int placed_point_phase(const UcadShell *shell)
{
    return move_point_phase(shell) || copy_point_phase(shell) || mirror_point_phase(shell) ||
           rotate_point_phase(shell);
}

static const char *pick_prompt(const UcadShell *shell)
{
    if (shell->pick_phase == UCAD_PICK_BREAK_FIRST || shell->pick_phase == UCAD_PICK_BREAK_SECOND ||
        placed_point_phase(shell) || dim_point_phase(shell)) {
        const char *of = osnap_prompt(shell->osnap_override);
        if (of) {
            return of;
        }
    }
    if (shell->pick_phase == UCAD_PICK_JOIN || shell->pick_phase == UCAD_PICK_EXPLODE ||
        shell->pick_phase == UCAD_PICK_MOVE || shell->pick_phase == UCAD_PICK_ERASE ||
        shell->pick_phase == UCAD_PICK_COPY || shell->pick_phase == UCAD_PICK_MIRROR ||
        shell->pick_phase == UCAD_PICK_ROTATE) {
        return "Select objects:";
    }
    if (shell->pick_phase == UCAD_PICK_TRIM_EDGES) {
        return "Select objects or <select all>:";
    }
    if (shell->pick_phase == UCAD_PICK_TRIM_OBJECT) {
        return "Select object to trim:";
    }
    if (shell->pick_phase == UCAD_PICK_HATCH_POINT) {
        return "Pick internal point or [Select objects]:";
    }
    if (shell->pick_phase == UCAD_PICK_HATCH_OBJS) {
        return "Select objects:";
    }
    if (shell->pick_phase == UCAD_PICK_MOVE_BASE) {
        return "Specify base point or [Displacement] <Displacement>:";
    }
    if (shell->pick_phase == UCAD_PICK_MOVE_SECOND) {
        return "Specify second point or <use first point as displacement>:";
    }
    if (shell->pick_phase == UCAD_PICK_MOVE_DISP || shell->pick_phase == UCAD_PICK_COPY_DISP) {
        return "Specify displacement <0,0>:";
    }
    if (shell->pick_phase == UCAD_PICK_COPY_BASE) {
        return "Specify base point or [Displacement] <Displacement>:";
    }
    if (shell->pick_phase == UCAD_PICK_COPY_SECOND) {
        if (shell->copy_undo) {
            return "Specify second point or [Exit/Undo] <Exit>:";
        }
        return "Specify second point or <use first point as displacement>:";
    }
    if (shell->pick_phase == UCAD_PICK_MIRROR_FIRST) {
        return "Specify first point of mirror line:";
    }
    if (shell->pick_phase == UCAD_PICK_MIRROR_SECOND) {
        return "Specify second point of mirror line:";
    }
    if (shell->pick_phase == UCAD_PICK_MIRROR_ERASE) {
        return "Erase source objects? [Yes/No] <N>:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_BASE) {
        return "Specify base point:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_ANGLE) {
        return "Specify rotation angle or [Copy/Reference]:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_REF) {
        return "Specify the reference angle <0>:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_NEW) {
        return "Specify the new angle or [Points] <0>:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_NEW1) {
        return "Specify first point:";
    }
    if (shell->pick_phase == UCAD_PICK_ROTATE_REF2 || shell->pick_phase == UCAD_PICK_ROTATE_NEW2) {
        return "Specify second point:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_FIRST) {
        return "Specify first extension line origin or <select object>:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_SECOND) {
        return "Specify second extension line origin:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_OBJECT) {
        return "Select object to dimension:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_PLACE) {
        return "Specify dimension line location or [Text/Horizontal/Vertical/Rotated]:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGLE) {
        return "Specify angle of dimension line <0>:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGLE2) {
        return "Specify second point:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_TEXT) {
        return "Enter dimension text <measured>:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_RADIUS || shell->pick_phase == UCAD_PICK_DIM_DIAMETER) {
        return "Select arc or circle:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_RADIUS_PLACE || shell->pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE) {
        return "Specify dimension line location or [Text]:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR) {
        return "Select arc, circle, line, or <specify vertex>:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_LINE) {
        return "Select second line:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_VERTEX) {
        return "Specify angle vertex:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_FIRST) {
        return "Specify first angle endpoint:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
        return "Specify second angle endpoint:";
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
        return "Specify dimension arc line location or [Text]:";
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_OBJECT) {
        return "Select object:";
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_FIRST) {
        return "Specify first break point:";
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_SECOND) {
        return "Specify second break point or [First point]:";
    }
    return "Ready";
}

static void reopen_pick(UcadShell *shell, const char *status)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static void end_pick(UcadShell *shell, const char *status)
{
    clear_fillet_session(shell);
    clear_copy_undo(shell);
    shell->rotate_copy = 0;
    shell->rotate_ref = 0.0;
    shell->dim_lock = -1;
    shell->dim_radial = 0;
    shell->dim_angle = 0.0;
    shell->dim_text[0] = 0;
    shell->pick_phase = UCAD_PICK_NONE;
    shell->pick_line = -1;
    shell->sel_down = 0;
    shell->sel_dragging = 0;
    ucad_osnap_drop_point(shell);
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static int fillet_phase(const UcadShell *shell)
{
    return shell->pick_phase >= UCAD_PICK_FILLET_FIRST && shell->pick_phase <= UCAD_PICK_FILLET_POLY;
}

static int fillet_object_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_FILLET_FIRST || shell->pick_phase == UCAD_PICK_FILLET_SECOND ||
           shell->pick_phase == UCAD_PICK_FILLET_POLY;
}

static void show_fillet(UcadShell *shell)
{
    char text[160];
    if (shell->pick_phase == UCAD_PICK_FILLET_SECOND) {
        snprintf(text, sizeof text, "Select second object or shift-select to apply corner or [Radius]:");
    } else if (shell->pick_phase == UCAD_PICK_FILLET_RADIUS) {
        snprintf(text, sizeof text, "Specify fillet radius <%.6g>:", shell->fillet_radius);
    } else if (shell->pick_phase == UCAD_PICK_FILLET_TRIM) {
        snprintf(text, sizeof text, "Enter Trim mode option [Trim/No trim] <%s>:",
                 shell->fillet_trim ? "Trim" : "No trim");
    } else if (shell->pick_phase == UCAD_PICK_FILLET_POLY) {
        snprintf(text, sizeof text, "Select 2D polyline or [Radius]:");
    } else {
        snprintf(text, sizeof text, "Select first object or [Undo/Polyline/Radius/Trim/Multiple]:");
    }
    reopen_pick(shell, text);
}

static void fillet_finish(UcadShell *shell, int code)
{
    const char *error = "Cannot fillet these objects.";
    if (code == 1) {
        shell->fillet_done = 1;
        if (shell->fillet_multiple) {
            shell->pick_phase = UCAD_PICK_FILLET_FIRST;
            shell->pick_line = -1;
            show_fillet(shell);
            return;
        }
        end_pick(shell, "Fillet");
        return;
    }
    if (code == 2) {
        error = "Nothing to fillet.";
    } else if (code == -1) {
        error = "Out of memory";
    } else if (code == -2) {
        error = "Lines are parallel.";
    } else if (code == -3) {
        error = "Radius is too large.";
    }
    if (shell->fillet_multiple) {
        shell->pick_phase = UCAD_PICK_FILLET_FIRST;
        shell->pick_line = -1;
        reopen_pick(shell, error);
        return;
    }
    end_pick(shell, error);
}

static void remember_fillet(UcadShell *shell, int modified, int i0, const UcadEntity *e0, int i1, const UcadEntity *e1,
                            int arc)
{
    FilletUndo *node = calloc(1, sizeof *node);
    if (!node) {
        return;
    }
    node->next = shell->fillet_undo;
    node->modified = modified;
    node->count = e1 ? 2 : 1;
    node->index[0] = i0;
    node->before[0] = *e0;
    if (e1) {
        node->index[1] = i1;
        node->before[1] = *e1;
    } else {
        node->index[1] = -1;
    }
    node->arc = arc;
    shell->fillet_undo = node;
}

static void run_line_fillet(UcadShell *shell, UcadDrawing *drawing, int first, int second, double x0, double y0,
                            double x1, double y1, double radius)
{
    if (!drawing || first < 0 || second < 0 || first >= drawing->ent_count || second >= drawing->ent_count) {
        fillet_finish(shell, 0);
        return;
    }
    UcadEntity saved0 = drawing->entities[first];
    UcadEntity saved1 = drawing->entities[second];
    int modified = drawing->modified;
    int before = drawing->ent_count;
    int code = ucad_lines_fillet(drawing, first, second, x0, y0, x1, y1, radius, shell->fillet_trim);
    if (code == 1) {
        int arc = drawing->ent_count > before ? drawing->ent_count - 1 : -1;
        remember_fillet(shell, modified, first, &saved0, second, &saved1, arc);
        ucad_selection_clear(drawing);
    }
    fillet_finish(shell, code);
}

static void run_poly_fillet(UcadShell *shell, UcadDrawing *drawing, int index)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        fillet_finish(shell, 0);
        return;
    }
    UcadEntity saved = drawing->entities[index];
    int modified = drawing->modified;
    int code = ucad_poly_fillet(drawing, index, shell->fillet_radius);
    if (code == 1) {
        remember_fillet(shell, modified, index, &saved, -1, NULL, -1);
        ucad_selection_clear(drawing);
    }
    fillet_finish(shell, code);
}

static int undo_fillet(UcadShell *shell, UcadDrawing *drawing)
{
    FilletUndo *node = shell->fillet_undo;
    if (!node || !drawing) {
        reopen_pick(shell, "Nothing to undo.");
        return 0;
    }
    shell->fillet_undo = node->next;
    for (int i = 0; i < node->count; i++) {
        int idx = node->index[i];
        if (idx >= 0 && idx < drawing->ent_count) {
            drawing->entities[idx] = node->before[i];
        }
    }
    if (node->arc >= 0 && node->arc < drawing->ent_count) {
        drawing->entities[node->arc].kind = UCAD_ENT_NONE;
        drawing->entities[node->arc].selected = 0;
    }
    drawing->modified = node->modified;
    free(node);
    if (!shell->fillet_undo) {
        shell->fillet_done = 0;
    }
    shell->pick_phase = UCAD_PICK_FILLET_FIRST;
    shell->pick_line = -1;
    show_fillet(shell);
    return 1;
}

static void answer_fillet_radius(UcadShell *shell, const char *text)
{
    const char *cursor = text ? text : "";
    while (*cursor == ' ' || *cursor == '\t') {
        cursor++;
    }
    if (*cursor == 0) {
        shell->pick_phase = shell->fillet_back ? shell->fillet_back : UCAD_PICK_FILLET_FIRST;
        show_fillet(shell);
        return;
    }
    char *end = NULL;
    double value = strtod(cursor, &end);
    while (end && (*end == ' ' || *end == '\t')) {
        end++;
    }
    if (!end || end == cursor || *end || !isfinite(value) || value < 0.0) {
        reopen_pick(shell, "Value must be positive.");
        return;
    }
    shell->fillet_radius = value;
    shell->pick_phase = shell->fillet_back ? shell->fillet_back : UCAD_PICK_FILLET_FIRST;
    show_fillet(shell);
}

static void answer_fillet_trim(UcadShell *shell, const char *text)
{
    char token[64];
    const char *cursor = text ? text : "";
    int took = take_token(cursor, token, sizeof token, &cursor);
    if (took == 0) {
        shell->pick_phase = shell->fillet_back ? shell->fillet_back : UCAD_PICK_FILLET_FIRST;
        show_fillet(shell);
        return;
    }
    if (took < 0) {
        show_fillet(shell);
        return;
    }
    if (same_word(token, "t") || same_word(token, "trim")) {
        shell->fillet_trim = 1;
    } else if (same_word(token, "n") || same_word(token, "no")) {
        shell->fillet_trim = 0;
    } else {
        show_fillet(shell);
        return;
    }
    shell->pick_phase = shell->fillet_back ? shell->fillet_back : UCAD_PICK_FILLET_FIRST;
    show_fillet(shell);
}

static int accept_fillet_hit(UcadShell *shell, UcadDrawing *drawing, int hit, double x, double y, int shift)
{
    if (!drawing || hit < 0 || hit >= drawing->ent_count) {
        reopen_pick(shell, "No object.");
        return 0;
    }
    remember_point(shell, x, y);
    UcadEntity *entity = &drawing->entities[hit];
    if (shell->pick_phase == UCAD_PICK_FILLET_POLY) {
        if (entity->kind != UCAD_ENT_POLY) {
            fillet_finish(shell, 0);
            return 0;
        }
        run_poly_fillet(shell, drawing, hit);
        return 0;
    }
    if (shell->pick_phase == UCAD_PICK_FILLET_FIRST) {
        if (entity->kind == UCAD_ENT_POLY) {
            run_poly_fillet(shell, drawing, hit);
            return 0;
        }
        if (entity->kind != UCAD_ENT_LINE) {
            fillet_finish(shell, 0);
            return 0;
        }
        shell->pick_line = hit;
        shell->pick_x = x;
        shell->pick_y = y;
        shell->pick_phase = UCAD_PICK_FILLET_SECOND;
        show_fillet(shell);
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_FILLET_SECOND) {
        if (entity->kind != UCAD_ENT_LINE) {
            fillet_finish(shell, 0);
            return 0;
        }
        double radius = shift ? 0.0 : shell->fillet_radius;
        run_line_fillet(shell, drawing, shell->pick_line, hit, shell->pick_x, shell->pick_y, x, y, radius);
        return 0;
    }
    return 0;
}

/* 1 keeps reading object tokens. 2 means the rest of the line answers radius or trim. 0 stops. */
static int handle_fillet_token(UcadShell *shell, UcadDrawing *drawing, const char *token)
{
    int phase = shell->pick_phase;
    if (phase == UCAD_PICK_FILLET_FIRST && (same_word(token, "u") || same_word(token, "undo"))) {
        return undo_fillet(shell, drawing);
    }
    if (phase == UCAD_PICK_FILLET_FIRST && (same_word(token, "p") || same_word(token, "polyline"))) {
        shell->pick_phase = UCAD_PICK_FILLET_POLY;
        shell->pick_line = -1;
        show_fillet(shell);
        return 1;
    }
    if ((phase == UCAD_PICK_FILLET_FIRST || phase == UCAD_PICK_FILLET_SECOND || phase == UCAD_PICK_FILLET_POLY) &&
        (same_word(token, "r") || same_word(token, "radius"))) {
        shell->fillet_back = phase;
        shell->pick_phase = UCAD_PICK_FILLET_RADIUS;
        show_fillet(shell);
        return 2;
    }
    if (phase == UCAD_PICK_FILLET_FIRST && (same_word(token, "t") || same_word(token, "trim"))) {
        shell->fillet_back = phase;
        shell->pick_phase = UCAD_PICK_FILLET_TRIM;
        show_fillet(shell);
        return 2;
    }
    if (phase == UCAD_PICK_FILLET_FIRST && (same_word(token, "m") || same_word(token, "multiple"))) {
        shell->fillet_multiple = 1;
        show_fillet(shell);
        return 1;
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        reopen_pick(shell, point_fail(got));
        return 0;
    }
    if (got == 0) {
        show_fillet(shell);
        return 0;
    }
    int hit = ucad_entity_at(drawing, x, y, 0.0);
    return accept_fillet_hit(shell, drawing, hit, x, y, 0);
}

static void feed_fillet(UcadShell *shell, UcadDrawing *drawing, const char *text)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    if (shell->pick_phase == UCAD_PICK_FILLET_RADIUS) {
        answer_fillet_radius(shell, text);
        return;
    }
    if (shell->pick_phase == UCAD_PICK_FILLET_TRIM) {
        answer_fillet_trim(shell, text);
        return;
    }
    char token[256];
    const char *cursor = text ? text : "";
    int any = 0;
    while (fillet_object_phase(shell)) {
        int took = take_token(cursor, token, sizeof token, &cursor);
        if (took == 0) {
            break;
        }
        any = 1;
        if (took < 0) {
            show_fillet(shell);
            return;
        }
        int step = handle_fillet_token(shell, drawing, token);
        if (step == 0) {
            return;
        }
        if (step == 2) {
            const char *rest = cursor;
            while (*rest == ' ' || *rest == '\t') {
                rest++;
            }
            if (*rest == 0) {
                show_fillet(shell);
                return;
            }
            if (shell->pick_phase == UCAD_PICK_FILLET_RADIUS) {
                answer_fillet_radius(shell, rest);
            } else {
                answer_fillet_trim(shell, rest);
            }
            return;
        }
    }
    if (!any) {
        end_pick(shell, shell->fillet_done ? "Fillet" : "Ready");
        return;
    }
    if (fillet_object_phase(shell)) {
        show_fillet(shell);
    }
}

static int fillet_selectable(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!drawing || !entity || !entity->selected || entity->block_owned) {
        return 0;
    }
    if (entity->kind != UCAD_ENT_LINE && entity->kind != UCAD_ENT_POLY) {
        return 0;
    }
    if (entity->layer >= 0 && entity->layer < drawing->layer_count) {
        if (drawing->layers[entity->layer].off || drawing->layers[entity->layer].frozen) {
            return 0;
        }
    }
    return 1;
}

static void nearest_fillet_picks(const UcadEntity *a, const UcadEntity *b, double *ax, double *ay, double *bx,
                                 double *by)
{
    double a0x = 0.0;
    double a0y = 0.0;
    double a1x = 0.0;
    double a1y = 0.0;
    double b0x = 0.0;
    double b0y = 0.0;
    double b1x = 0.0;
    double b1y = 0.0;
    ucad_line_world(a, &a0x, &a0y, &a1x, &a1y);
    ucad_line_world(b, &b0x, &b0y, &b1x, &b1y);
    double best = hypot(a0x - b0x, a0y - b0y);
    *ax = a0x;
    *ay = a0y;
    *bx = b0x;
    *by = b0y;
    double d01 = hypot(a0x - b1x, a0y - b1y);
    if (d01 < best) {
        best = d01;
        *ax = a0x;
        *ay = a0y;
        *bx = b1x;
        *by = b1y;
    }
    double d10 = hypot(a1x - b0x, a1y - b0y);
    if (d10 < best) {
        best = d10;
        *ax = a1x;
        *ay = a1y;
        *bx = b0x;
        *by = b0y;
    }
    double d11 = hypot(a1x - b1x, a1y - b1y);
    if (d11 < best) {
        *ax = a1x;
        *ay = a1y;
        *bx = b1x;
        *by = b1y;
    }
}

static void start_fillet(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->fillet_multiple = 0;
    shell->fillet_done = 0;
    shell->fillet_back = 0;
    ucad_shell_drop_fillet(shell);
    int nline = 0;
    int npoly = 0;
    int lines[2] = {-1, -1};
    int poly = -1;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!fillet_selectable(drawing, entity)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE) {
            if (nline < 2) {
                lines[nline] = i;
            }
            nline++;
        } else {
            poly = i;
            npoly++;
        }
    }
    if (nline == 2 && npoly == 0) {
        int first = lines[0];
        int second = lines[1];
        if (drawing->entities[second].selected < drawing->entities[first].selected) {
            int swap = first;
            first = second;
            second = swap;
        }
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        nearest_fillet_picks(&drawing->entities[first], &drawing->entities[second], &ax, &ay, &bx, &by);
        run_line_fillet(shell, drawing, first, second, ax, ay, bx, by, shell->fillet_radius);
        return;
    }
    if (npoly == 1 && nline == 0) {
        run_poly_fillet(shell, drawing, poly);
        return;
    }
    shell->pick_phase = UCAD_PICK_FILLET_FIRST;
    shell->pick_line = -1;
    show_fillet(shell);
}

static void finish_join(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    if (ucad_selection_count(drawing) < 2) {
        end_pick(shell, "Select at least two lines.");
        return;
    }
    int joined = ucad_lines_join(drawing);
    if (joined > 0) {
        end_pick(shell, "Joined");
    } else if (joined < 0) {
        end_pick(shell, "Out of memory");
    } else {
        end_pick(shell, "Lines must meet end to end.");
    }
}

static void finish_explode(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    if (ucad_selection_model_count(drawing) <= 0) {
        end_pick(shell, "Nothing selected.");
        return;
    }
    int exploded = ucad_entities_explode(drawing);
    if (exploded > 0) {
        end_pick(shell, "Exploded");
    } else if (exploded < 0) {
        end_pick(shell, "Out of memory");
    } else {
        end_pick(shell, "Cannot explode.");
    }
}

static int erase_has_targets(const UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->selected && !entity->block_owned && entity->kind != UCAD_ENT_NONE) {
            return 1;
        }
    }
    return 0;
}

static void finish_erase(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    int erased = ucad_entities_erase(drawing);
    end_pick(shell, erased ? "Erase" : "Nothing selected.");
}

static void start_erase(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    if (erase_has_targets(drawing)) {
        finish_erase(shell, drawing);
        return;
    }
    shell->pick_phase = UCAD_PICK_ERASE;
    shell->pick_line = -1;
    reopen_pick(shell, pick_prompt(shell));
}

static void delete_forward(UcadShell *shell)
{
    if (shell->caret < 0 || shell->caret >= shell->command_len) {
        return;
    }
    memmove(shell->command + shell->caret, shell->command + shell->caret + 1,
            (size_t)(shell->command_len - shell->caret));
    shell->command_len--;
}

int ucad_shell_delete(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell) {
        return 0;
    }
    if (shell->layer_edit || shell->units_edit || shell->hatch_edit || shell->text_edit || shell->line_edit ||
        shell->dims_edit || shell->file_edit) {
        return 0;
    }
    if (shell->command_open) {
        delete_forward(shell);
        return 1;
    }
    if (shell->draw_mode != UCAD_DRAW_NONE || shell->pick_phase != UCAD_PICK_NONE || shell->close_phase ||
        shell->layer_delete_phase || shell->label_phase || shell->units_phase || shell->palette_on ||
        shell->units_menu || shell->hatch_menu || shell->text_phase != 0 || shell->text_menu ||
        shell->line_menu || shell->line_edit || shell->dims_menu || shell->dims_edit || shell->file_menu ||
        shell->file_phase) {
        return 0;
    }
    start_erase(shell, drawing);
    return 1;
}

static void finish_trim(UcadShell *shell, UcadDrawing *drawing)
{
    int done = shell->trim_done;
    shell->trim_all = 0;
    shell->trim_done = 0;
    if (drawing) {
        ucad_selection_clear(drawing);
    }
    end_pick(shell, done ? "Trim" : "Ready");
}

static int accept_trim_pick(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    int hit = ucad_trim_target_at(drawing, x, y, pad);
    if (hit < 0) {
        reopen_pick(shell, "No object.");
        return 0;
    }
    int code = ucad_entity_trim(drawing, hit, x, y, shell->trim_all);
    if (code < 0) {
        shell->trim_all = 0;
        shell->trim_done = 0;
        end_pick(shell, "Out of memory");
        return 0;
    }
    if (code == 2) {
        reopen_pick(shell, "Cannot trim this object.");
        return 0;
    }
    if (code != 1) {
        reopen_pick(shell, "Object does not intersect an edge.");
        return 0;
    }
    shell->trim_done = 1;
    remember_point(shell, x, y);
    return 1;
}

static void start_trim(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->trim_done = 0;
    shell->trim_all = 0;
    shell->pick_line = -1;
    if (ucad_selection_model_count(drawing) > 0) {
        shell->pick_phase = UCAD_PICK_TRIM_OBJECT;
    } else {
        shell->pick_phase = UCAD_PICK_TRIM_EDGES;
    }
    reopen_pick(shell, pick_prompt(shell));
}

static void start_explode(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    if (ucad_selection_model_count(drawing) > 0) {
        finish_explode(shell, drawing);
        return;
    }
    shell->pick_phase = UCAD_PICK_EXPLODE;
    shell->pick_line = -1;
    reopen_pick(shell, pick_prompt(shell));
}

static void start_join(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    if (ucad_selection_count(drawing) >= 2) {
        finish_join(shell, drawing);
        return;
    }
    shell->pick_phase = UCAD_PICK_JOIN;
    shell->pick_line = -1;
    reopen_pick(shell, pick_prompt(shell));
}

static int accept_break_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->pick_phase == UCAD_PICK_BREAK_FIRST) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_BREAK_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase != UCAD_PICK_BREAK_SECOND) {
        return 0;
    }
    int broken = ucad_line_break(drawing, shell->pick_line, shell->pick_x, shell->pick_y, x, y);
    if (broken > 0) {
        ucad_selection_clear(drawing);
        end_pick(shell, "Break");
    } else if (broken < 0) {
        end_pick(shell, "Out of memory");
    } else {
        end_pick(shell, "Object does not break.");
    }
    return 1;
}

static void apply_move(UcadShell *shell, UcadDrawing *drawing, double dx, double dy)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    int moved = ucad_entities_move(drawing, dx, dy);
    end_pick(shell, moved ? "Move" : "Nothing selected.");
}

static int accept_move_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->pick_phase == UCAD_PICK_MOVE_BASE) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_MOVE_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_MOVE_SECOND) {
        remember_point(shell, x, y);
        apply_move(shell, drawing, x - shell->pick_x, y - shell->pick_y);
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_MOVE_DISP) {
        remember_point(shell, x, y);
        apply_move(shell, drawing, x, y);
        return 1;
    }
    return 0;
}

static void finish_move_select(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing || ucad_selection_model_count(drawing) <= 0) {
        end_pick(shell, "Nothing selected.");
        return;
    }
    shell->pick_phase = UCAD_PICK_MOVE_BASE;
    ucad_osnap_drop_point(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void feed_pick(UcadShell *shell, UcadDrawing *drawing, const char *text);

static void start_move(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    if (ucad_selection_model_count(drawing) > 0) {
        shell->pick_phase = UCAD_PICK_MOVE_BASE;
        reopen_pick(shell, pick_prompt(shell));
        if (argument && argument[0]) {
            feed_pick(shell, drawing, argument);
        }
        return;
    }
    shell->pick_phase = UCAD_PICK_MOVE;
    reopen_pick(shell, pick_prompt(shell));
}

static void note_pick(UcadShell *shell, const char *status);

static int remember_copy(UcadShell *shell, UcadDrawing *drawing, int first, int count)
{
    CopyUndo *node = calloc(1, sizeof *node);
    if (!node) {
        return 0;
    }
    node->next = shell->copy_undo;
    node->modified = drawing ? drawing->modified : 1;
    node->first = first;
    node->count = count;
    shell->copy_undo = node;
    return 1;
}

static int apply_copy(UcadShell *shell, UcadDrawing *drawing, double dx, double dy, int stay)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return 0;
    }
    int modified = drawing->modified;
    int first = -1;
    int count = 0;
    int made = ucad_entities_copy(drawing, dx, dy, &first, &count);
    if (made < 0) {
        end_pick(shell, "Out of memory");
        return 0;
    }
    if (made == 0) {
        end_pick(shell, "Nothing selected.");
        return 0;
    }
    if (!stay) {
        end_pick(shell, "Copy");
        return 1;
    }
    if (!remember_copy(shell, drawing, first, count)) {
        end_pick(shell, "Out of memory");
        return 0;
    }
    ((CopyUndo *)shell->copy_undo)->modified = modified;
    shell->pick_line = 0;
    shell->pick_phase = UCAD_PICK_COPY_SECOND;
    reopen_pick(shell, pick_prompt(shell));
    return 1;
}

static void undo_copy(UcadShell *shell, UcadDrawing *drawing)
{
    CopyUndo *node = shell->copy_undo;
    if (!node || !drawing) {
        note_pick(shell, "Command has been completely undone.");
        return;
    }
    shell->copy_undo = node->next;
    for (int i = 0; i < node->count; i++) {
        int index = node->first + i;
        if (index >= 0 && index < drawing->ent_count) {
            drawing->entities[index].kind = UCAD_ENT_NONE;
            drawing->entities[index].selected = 0;
        }
    }
    drawing->modified = node->modified;
    free(node);
    shell->pick_phase = UCAD_PICK_COPY_SECOND;
    reopen_pick(shell, pick_prompt(shell));
}

static int accept_copy_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->pick_phase == UCAD_PICK_COPY_BASE) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_COPY_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_COPY_SECOND) {
        remember_point(shell, x, y);
        return apply_copy(shell, drawing, x - shell->pick_x, y - shell->pick_y, 1);
    }
    if (shell->pick_phase == UCAD_PICK_COPY_DISP) {
        remember_point(shell, x, y);
        return apply_copy(shell, drawing, x, y, 0);
    }
    return 0;
}

static void finish_copy_select(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing || ucad_selection_model_count(drawing) <= 0) {
        end_pick(shell, "Nothing selected.");
        return;
    }
    shell->pick_phase = UCAD_PICK_COPY_BASE;
    ucad_osnap_drop_point(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_copy(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    clear_copy_undo(shell);
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    if (ucad_selection_model_count(drawing) > 0) {
        shell->pick_phase = UCAD_PICK_COPY_BASE;
        reopen_pick(shell, pick_prompt(shell));
        if (argument && argument[0]) {
            feed_pick(shell, drawing, argument);
        }
        return;
    }
    shell->pick_phase = UCAD_PICK_COPY;
    reopen_pick(shell, pick_prompt(shell));
}

static int accept_mirror_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    if (shell->pick_phase == UCAD_PICK_MIRROR_FIRST) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_MIRROR_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase != UCAD_PICK_MIRROR_SECOND) {
        return 0;
    }
    double dx = x - shell->pick_x;
    double dy = y - shell->pick_y;
    if (!(dx * dx + dy * dy > 1.0e-18)) {
        note_pick(shell, "Points are coincident.");
        return 0;
    }
    remember_point(shell, x, y);
    shell->pick_phase = UCAD_PICK_MIRROR_ERASE;
    shell->circle_x = x;
    shell->circle_y = y;
    reopen_pick(shell, pick_prompt(shell));
    (void)drawing;
    return 1;
}

static void finish_mirror(UcadShell *shell, UcadDrawing *drawing, int keep_source)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    int made = ucad_entities_mirror(drawing, shell->pick_x, shell->pick_y, shell->circle_x, shell->circle_y,
                                    keep_source);
    if (made < 0) {
        end_pick(shell, "Out of memory");
        return;
    }
    end_pick(shell, made > 0 ? "Mirror" : "Nothing selected.");
}

static void finish_mirror_select(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing || ucad_selection_model_count(drawing) <= 0) {
        end_pick(shell, "Nothing selected.");
        return;
    }
    shell->pick_phase = UCAD_PICK_MIRROR_FIRST;
    ucad_osnap_drop_point(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_mirror(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    if (ucad_selection_model_count(drawing) > 0) {
        shell->pick_phase = UCAD_PICK_MIRROR_FIRST;
        reopen_pick(shell, pick_prompt(shell));
        if (argument && argument[0]) {
            feed_pick(shell, drawing, argument);
        }
        return;
    }
    shell->pick_phase = UCAD_PICK_MIRROR;
    reopen_pick(shell, pick_prompt(shell));
}

static int points_apart(double x0, double y0, double x1, double y1)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    return dx * dx + dy * dy > 1.0e-18;
}

static double point_degrees(double x0, double y0, double x1, double y1)
{
    return atan2(y1 - y0, x1 - x0) * (180.0 / k_pi);
}

static void finish_rotate(UcadShell *shell, UcadDrawing *drawing, double degrees)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    int made = ucad_entities_rotate(drawing, shell->pick_x, shell->pick_y, degrees, shell->rotate_copy);
    if (made < 0) {
        end_pick(shell, "Out of memory");
        return;
    }
    end_pick(shell, made > 0 ? "Rotate" : "Nothing selected.");
}

static int accept_rotate_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    int phase = shell->pick_phase;
    if (phase == UCAD_PICK_ROTATE_BASE) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_ROTATE_ANGLE;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_ROTATE_ANGLE || phase == UCAD_PICK_ROTATE_NEW) {
        if (!points_apart(shell->pick_x, shell->pick_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        remember_point(shell, x, y);
        double deg = point_degrees(shell->pick_x, shell->pick_y, x, y);
        if (phase == UCAD_PICK_ROTATE_NEW) {
            deg -= shell->rotate_ref;
        }
        finish_rotate(shell, drawing, deg);
        return 1;
    }
    if (phase == UCAD_PICK_ROTATE_REF) {
        shell->circle_x = x;
        shell->circle_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_ROTATE_REF2;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_ROTATE_REF2) {
        if (!points_apart(shell->circle_x, shell->circle_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        remember_point(shell, x, y);
        shell->rotate_ref = point_degrees(shell->circle_x, shell->circle_y, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_ROTATE_NEW;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_ROTATE_NEW1) {
        shell->circle_x = x;
        shell->circle_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_ROTATE_NEW2;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_ROTATE_NEW2) {
        if (!points_apart(shell->circle_x, shell->circle_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        remember_point(shell, x, y);
        finish_rotate(shell, drawing, point_degrees(shell->circle_x, shell->circle_y, x, y) - shell->rotate_ref);
        return 1;
    }
    return 0;
}

static void finish_rotate_select(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing || ucad_selection_model_count(drawing) <= 0) {
        end_pick(shell, "Nothing selected.");
        return;
    }
    shell->pick_phase = UCAD_PICK_ROTATE_BASE;
    ucad_osnap_drop_point(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_rotate(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->rotate_copy = 0;
    shell->rotate_ref = 0.0;
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    if (ucad_selection_model_count(drawing) > 0) {
        shell->pick_phase = UCAD_PICK_ROTATE_BASE;
        reopen_pick(shell, pick_prompt(shell));
        if (argument && argument[0]) {
            feed_pick(shell, drawing, argument);
        }
        return;
    }
    shell->pick_phase = UCAD_PICK_ROTATE;
    reopen_pick(shell, pick_prompt(shell));
}

static void note_pick(UcadShell *shell, const char *status)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static void dim_to_place(UcadShell *shell)
{
    ucad_osnap_drop_point(shell);
    if (shell->dim_radial == 1) {
        shell->pick_phase = UCAD_PICK_DIM_RADIUS_PLACE;
    } else if (shell->dim_radial == 2) {
        shell->pick_phase = UCAD_PICK_DIM_DIAMETER_PLACE;
    } else if (shell->dim_radial == 3) {
        shell->pick_phase = UCAD_PICK_DIM_ANGULAR_PLACE;
    } else {
        shell->pick_phase = UCAD_PICK_DIM_PLACE;
    }
    reopen_pick(shell, pick_prompt(shell));
}

/* An arc's arrow stays on the sweep. The placement point moves with it so the
   text and the arrow still share the one point the add call stores. */
static void clamp_radial_place(const UcadShell *shell, double *x, double *y)
{
    if (!shell || (shell->dim_radial != 1 && shell->dim_radial != 2) || shell->dim_lock != 1) {
        return;
    }
    double cx = shell->pick_x;
    double cy = shell->pick_y;
    double radius = hypot(shell->circle_x - cx, shell->circle_y - cy);
    if (!(radius > 0.0) || !isfinite(*x) || !isfinite(*y)) {
        return;
    }
    double ang = atan2(*y - cy, *x - cx);
    double span = shell->dim_ay - shell->dim_ax;
    if (!(span > 0.0)) {
        return;
    }
    if (wrap_pos(ang - shell->dim_ax) <= span + 1.0e-9) {
        return;
    }
    double d0 = wrap_pos(ang - shell->dim_ax);
    if (d0 > k_pi) {
        d0 = 2.0 * k_pi - d0;
    }
    double d1 = wrap_pos(ang - shell->dim_ay);
    if (d1 > k_pi) {
        d1 = 2.0 * k_pi - d1;
    }
    double use = d0 <= d1 ? shell->dim_ax : shell->dim_ay;
    *x = cx + cos(use) * radius;
    *y = cy + sin(use) * radius;
}

static void farther_end(double vx, double vy, double x0, double y0, double x1, double y1, double *ox, double *oy)
{
    double d0 = (x0 - vx) * (x0 - vx) + (y0 - vy) * (y0 - vy);
    double d1 = (x1 - vx) * (x1 - vx) + (y1 - vy) * (y1 - vy);
    if (d1 >= d0) {
        *ox = x1;
        *oy = y1;
    } else {
        *ox = x0;
        *oy = y0;
    }
}

static int line_cross(double px, double py, double dx, double dy, double qx, double qy, double ex, double ey,
                      double *ox, double *oy)
{
    double den = dx * ey - dy * ex;
    if (fabs(den) < 1.0e-12) {
        return 0;
    }
    double t = ((qx - px) * ey - (qy - py) * ex) / den;
    *ox = px + t * dx;
    *oy = py + t * dy;
    return isfinite(*ox) && isfinite(*oy);
}

static int accept_dim_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    int phase = shell->pick_phase;
    if (phase == UCAD_PICK_DIM_FIRST) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_DIM_SECOND) {
        shell->circle_x = x;
        shell->circle_y = y;
        remember_point(shell, x, y);
        shell->dim_lock = -1;
        dim_to_place(shell);
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGLE) {
        shell->dim_ax = x;
        shell->dim_ay = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_ANGLE2;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGLE2) {
        if (!points_apart(shell->dim_ax, shell->dim_ay, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        remember_point(shell, x, y);
        shell->dim_angle = point_degrees(shell->dim_ax, shell->dim_ay, x, y);
        shell->dim_lock = 2;
        dim_to_place(shell);
        return 1;
    }
    if (phase == UCAD_PICK_DIM_PLACE) {
        double angle = ucad_dim_linear_angle(shell->dim_lock, shell->dim_angle, shell->pick_x, shell->pick_y,
                                             shell->circle_x, shell->circle_y, x, y);
        const char *over = shell->dim_text[0] ? shell->dim_text : NULL;
        if (!ucad_drawing_add_dim_linear(drawing, shell->pick_x, shell->pick_y, shell->circle_x, shell->circle_y, x,
                                         y, angle, over)) {
            end_pick(shell, "Out of memory");
            return 0;
        }
        remember_point(shell, x, y);
        end_pick(shell, "Dimlinear");
        return 1;
    }
    if (phase == UCAD_PICK_DIM_RADIUS_PLACE || phase == UCAD_PICK_DIM_DIAMETER_PLACE) {
        if (!points_apart(shell->pick_x, shell->pick_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        clamp_radial_place(shell, &x, &y);
        double radius = hypot(shell->circle_x - shell->pick_x, shell->circle_y - shell->pick_y);
        const char *over = shell->dim_text[0] ? shell->dim_text : NULL;
        int ok = phase == UCAD_PICK_DIM_DIAMETER_PLACE
                     ? ucad_drawing_add_dim_diameter(drawing, shell->pick_x, shell->pick_y, radius, x, y, over)
                     : ucad_drawing_add_dim_radius(drawing, shell->pick_x, shell->pick_y, radius, x, y, over);
        if (!ok) {
            end_pick(shell, "Out of memory");
            return 0;
        }
        remember_point(shell, x, y);
        end_pick(shell, phase == UCAD_PICK_DIM_DIAMETER_PLACE ? "Dimdiameter" : "Dimradius");
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGULAR_VERTEX) {
        shell->pick_x = x;
        shell->pick_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_ANGULAR_FIRST;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGULAR_FIRST) {
        if (!points_apart(shell->pick_x, shell->pick_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        shell->circle_x = x;
        shell->circle_y = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_ANGULAR_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
        if (!points_apart(shell->pick_x, shell->pick_y, x, y)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        if (shell->pick_line == 2) {
            double radius = hypot(shell->circle_x - shell->pick_x, shell->circle_y - shell->pick_y);
            double ang = atan2(y - shell->pick_y, x - shell->pick_x);
            x = shell->pick_x + cos(ang) * radius;
            y = shell->pick_y + sin(ang) * radius;
        }
        shell->dim_ax = x;
        shell->dim_ay = y;
        remember_point(shell, x, y);
        dim_to_place(shell);
        return 1;
    }
    if (phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
        if (!points_apart(shell->pick_x, shell->pick_y, x, y) ||
            !points_apart(shell->pick_x, shell->pick_y, shell->circle_x, shell->circle_y) ||
            !points_apart(shell->pick_x, shell->pick_y, shell->dim_ax, shell->dim_ay)) {
            note_pick(shell, "Points are coincident.");
            return 0;
        }
        double radius = hypot(x - shell->pick_x, y - shell->pick_y);
        int wedge = shell->dim_lock ? 0
                                    : ucad_dim_angular_wedge(shell->pick_x, shell->pick_y, shell->circle_x,
                                                             shell->circle_y, shell->dim_ax, shell->dim_ay, x, y);
        const char *over = shell->dim_text[0] ? shell->dim_text : NULL;
        if (!ucad_drawing_add_dim_angular(drawing, shell->pick_x, shell->pick_y, shell->circle_x, shell->circle_y,
                                         shell->dim_ax, shell->dim_ay, radius, wedge, over)) {
            end_pick(shell, "Out of memory");
            return 0;
        }
        remember_point(shell, x, y);
        end_pick(shell, "Dimangular");
        return 1;
    }
    return 0;
}

static int accept_dim_curve(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad, int radial)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    int is_arc = 0;
    if (!ucad_dim_curve_at(drawing, x, y, pad, &cx, &cy, &radius, &a0, &a1, &is_arc)) {
        note_pick(shell, "No object.");
        return 0;
    }
    shell->pick_x = cx;
    shell->pick_y = cy;
    shell->circle_x = cx + radius;
    shell->circle_y = cy;
    shell->dim_ax = a0;
    shell->dim_ay = a1;
    shell->dim_lock = is_arc ? 1 : 0;
    shell->dim_radial = radial;
    remember_point(shell, x, y);
    dim_to_place(shell);
    return 1;
}

static int accept_dim_radius(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    return accept_dim_curve(shell, drawing, x, y, pad, 1);
}

static int accept_dim_diameter(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    return accept_dim_curve(shell, drawing, x, y, pad, 2);
}

static int accept_dim_angular(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    UcadAngularHit hit;
    if (!ucad_dim_angular_at(drawing, x, y, pad, &hit)) {
        note_pick(shell, "No object.");
        return 0;
    }
    shell->dim_radial = 3;
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR_LINE) {
        double vx = 0.0;
        double vy = 0.0;
        double l1x = 0.0;
        double l1y = 0.0;
        double l2x = 0.0;
        double l2y = 0.0;
        if (hit.kind != UCAD_ANG_LINE ||
            !line_cross(shell->pick_x, shell->pick_y, shell->circle_x - shell->pick_x, shell->circle_y - shell->pick_y,
                        hit.x0, hit.y0, hit.x1 - hit.x0, hit.y1 - hit.y0, &vx, &vy)) {
            note_pick(shell, "Lines are parallel.");
            return 0;
        }
        farther_end(vx, vy, shell->pick_x, shell->pick_y, shell->circle_x, shell->circle_y, &l1x, &l1y);
        farther_end(vx, vy, hit.x0, hit.y0, hit.x1, hit.y1, &l2x, &l2y);
        shell->pick_x = vx;
        shell->pick_y = vy;
        shell->circle_x = l1x;
        shell->circle_y = l1y;
        shell->dim_ax = l2x;
        shell->dim_ay = l2y;
        shell->dim_lock = 0;
        shell->pick_line = 0;
        remember_point(shell, x, y);
        dim_to_place(shell);
        return 1;
    }
    if (hit.kind == UCAD_ANG_LINE) {
        shell->pick_x = hit.x0;
        shell->pick_y = hit.y0;
        shell->circle_x = hit.x1;
        shell->circle_y = hit.y1;
        shell->pick_line = 0;
        shell->dim_lock = 0;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_ANGULAR_LINE;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (hit.kind == UCAD_ANG_ARC) {
        shell->pick_x = hit.cx;
        shell->pick_y = hit.cy;
        shell->circle_x = hit.cx + hit.radius * cos(hit.a0);
        shell->circle_y = hit.cy + hit.radius * sin(hit.a0);
        shell->dim_ax = hit.cx + hit.radius * cos(hit.a1);
        shell->dim_ay = hit.cy + hit.radius * sin(hit.a1);
        shell->pick_line = 1;
        shell->dim_lock = 1;
        remember_point(shell, x, y);
        dim_to_place(shell);
        return 1;
    }
    {
        double ang = atan2(y - hit.cy, x - hit.cx);
        shell->pick_x = hit.cx;
        shell->pick_y = hit.cy;
        shell->circle_x = hit.cx + hit.radius * cos(ang);
        shell->circle_y = hit.cy + hit.radius * sin(ang);
        shell->pick_line = 2;
        shell->dim_lock = 0;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_DIM_ANGULAR_SECOND;
        reopen_pick(shell, pick_prompt(shell));
    }
    return 1;
}

static int accept_dim_object(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad)
{
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    if (!ucad_dim_segment_at(drawing, x, y, pad, &x0, &y0, &x1, &y1)) {
        note_pick(shell, "No object.");
        return 0;
    }
    shell->pick_x = x0;
    shell->pick_y = y0;
    shell->circle_x = x1;
    shell->circle_y = y1;
    shell->dim_lock = -1;
    remember_point(shell, x, y);
    dim_to_place(shell);
    return 1;
}

static int handle_dim_token(UcadShell *shell, UcadDrawing *drawing, const char *token)
{
    if (shell->pick_phase == UCAD_PICK_DIM_PLACE) {
        if (same_word(token, "t") || same_word(token, "text")) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_DIM_TEXT;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (same_word(token, "h") || same_word(token, "horizontal")) {
            shell->dim_lock = 0;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (same_word(token, "v") || same_word(token, "vertical")) {
            shell->dim_lock = 1;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (same_word(token, "r") || same_word(token, "rotated")) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_DIM_ANGLE;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
    }
    if (shell->pick_phase == UCAD_PICK_DIM_RADIUS_PLACE || shell->pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE ||
        shell->pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE) {
        if (same_word(token, "t") || same_word(token, "text")) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_DIM_TEXT;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGLE) {
        double number = 0.0;
        if (circle_number(token, &number)) {
            shell->dim_angle = number;
            shell->dim_lock = 2;
            dim_to_place(shell);
            return 1;
        }
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        note_pick(shell, point_fail(got));
        return 0;
    }
    if (got == 0 && marked_length(token) &&
        (shell->pick_phase == UCAD_PICK_DIM_SECOND || shell->pick_phase == UCAD_PICK_DIM_PLACE ||
         shell->pick_phase == UCAD_PICK_DIM_RADIUS_PLACE || shell->pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE ||
         shell->pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE)) {
        double dist = 0.0;
        int numbered = direct_length(drawing, token, &dist);
        if (numbered < 0) {
            note_pick(shell, "Drawing unit is unitless");
            return 0;
        }
        if (numbered == 1) {
            double base_x = shell->pick_x;
            double base_y = shell->pick_y;
            if (shell->pick_phase == UCAD_PICK_DIM_PLACE) {
                base_x = shell->circle_x;
                base_y = shell->circle_y;
            }
            int placed = place_distance(shell, base_x, base_y, dist, &x, &y);
            if (placed == -3) {
                note_pick(shell, "Value must be positive and nonzero.");
                return 0;
            }
            if (placed == -2) {
                note_pick(shell, "Points are coincident.");
                return 0;
            }
            got = 1;
        }
    }
    if (got == 0) {
        note_pick(shell, "Point or option keyword required.");
        return 0;
    }
    if (shell->pick_phase == UCAD_PICK_DIM_OBJECT) {
        return accept_dim_object(shell, drawing, x, y, 0.0);
    }
    if (shell->pick_phase == UCAD_PICK_DIM_RADIUS) {
        return accept_dim_radius(shell, drawing, x, y, 0.0);
    }
    if (shell->pick_phase == UCAD_PICK_DIM_DIAMETER) {
        return accept_dim_diameter(shell, drawing, x, y, 0.0);
    }
    if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_LINE) {
        return accept_dim_angular(shell, drawing, x, y, 0.0);
    }
    return accept_dim_point(shell, drawing, x, y);
}

static void start_dimlinear(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->dim_lock = -1;
    shell->dim_radial = 0;
    shell->dim_angle = 0.0;
    shell->dim_text[0] = 0;
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    shell->pick_phase = UCAD_PICK_DIM_FIRST;
    ucad_shell_show_dim(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_dimradius(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->dim_lock = -1;
    shell->dim_radial = 1;
    shell->dim_angle = 0.0;
    shell->dim_text[0] = 0;
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    shell->pick_phase = UCAD_PICK_DIM_RADIUS;
    ucad_shell_show_dim(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_dimdiameter(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->dim_lock = -1;
    shell->dim_radial = 2;
    shell->dim_angle = 0.0;
    shell->dim_text[0] = 0;
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    shell->pick_phase = UCAD_PICK_DIM_DIAMETER;
    ucad_shell_show_dim(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void start_dimangular(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    shell->dim_lock = -1;
    shell->dim_radial = 3;
    shell->dim_angle = 0.0;
    shell->dim_text[0] = 0;
    shell->pick_line = -1;
    ucad_osnap_drop_point(shell);
    shell->pick_phase = UCAD_PICK_DIM_ANGULAR;
    ucad_shell_show_dim(shell);
    reopen_pick(shell, pick_prompt(shell));
}

static void finish_hatch(UcadShell *shell)
{
    int made = shell->pick_line >= 0;
    end_pick(shell, made ? "Hatch" : "Ready");
}

static int accept_hatch_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    int index = -1;
    int added = ucad_drawing_hatch_point(drawing, x, y, &index);
    if (added < 0) {
        end_pick(shell, "Out of memory");
        return 0;
    }
    if (added == 0) {
        note_pick(shell, "Valid hatch boundary not found.");
        return 0;
    }
    shell->pick_line = index;
    remember_point(shell, x, y);
    reopen_pick(shell, pick_prompt(shell));
    return 1;
}

static void undo_hatch(UcadShell *shell, UcadDrawing *drawing)
{
    int index = shell->pick_line;
    if (!drawing || index < 0 || index >= drawing->ent_count || drawing->entities[index].kind != UCAD_ENT_HATCH) {
        note_pick(shell, "Command has been completely undone.");
        return;
    }
    drawing->entities[index].kind = UCAD_ENT_NONE;
    shell->pick_line = -1;
    drawing->modified = 1;
    reopen_pick(shell, pick_prompt(shell));
}

static void finish_hatch_select(UcadShell *shell, UcadDrawing *drawing)
{
    int index = -1;
    int added = ucad_drawing_hatch_selected(drawing, &index);
    if (added < 0) {
        end_pick(shell, "Out of memory");
        return;
    }
    if (added == 0) {
        int any = drawing && ucad_selection_model_count(drawing) > 0;
        end_pick(shell, any ? "Valid hatch boundary not found." : "Nothing selected.");
        return;
    }
    ucad_selection_clear(drawing);
    end_pick(shell, "Hatch");
}

static void start_hatch(UcadShell *shell, UcadDrawing *drawing)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    ucad_shell_show_hatch(shell);
    int index = -1;
    int added = ucad_drawing_hatch_selected(drawing, &index);
    if (added < 0) {
        snprintf(shell->status, sizeof shell->status, "Out of memory");
        return;
    }
    if (added > 0) {
        ucad_selection_clear(drawing);
        shell->pick_phase = UCAD_PICK_NONE;
        snprintf(shell->status, sizeof shell->status, "Hatch");
        return;
    }
    shell->pick_line = -1;
    shell->pick_phase = UCAD_PICK_HATCH_POINT;
    reopen_pick(shell, pick_prompt(shell));
}

static int handle_pick_token(UcadShell *shell, UcadDrawing *drawing, const char *token)
{
    if (shell->pick_phase == UCAD_PICK_HATCH_POINT) {
        if (same_word(token, "s") || same_word(token, "select")) {
            ucad_selection_clear(drawing);
            shell->pick_phase = UCAD_PICK_HATCH_OBJS;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (same_word(token, "u") || same_word(token, "undo")) {
            int had = shell->pick_line >= 0;
            undo_hatch(shell, drawing);
            return had && shell->pick_phase == UCAD_PICK_HATCH_POINT;
        }
        double x = 0.0;
        double y = 0.0;
        int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
        if (got < 0) {
            note_pick(shell, point_fail(got));
            return 0;
        }
        if (got == 0) {
            note_pick(shell, "Point or option keyword required.");
            return 0;
        }
        return accept_hatch_point(shell, drawing, x, y);
    }
    if (shell->pick_phase == UCAD_PICK_TRIM_OBJECT) {
        double x = 0.0;
        double y = 0.0;
        int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
        if (got < 0) {
            reopen_pick(shell, point_fail(got));
            return 0;
        }
        if (got == 0) {
            reopen_pick(shell, "Point or option keyword required.");
            return 0;
        }
        return accept_trim_pick(shell, drawing, x, y, 0.0);
    }
    if (shell->pick_phase == UCAD_PICK_JOIN || shell->pick_phase == UCAD_PICK_EXPLODE ||
        shell->pick_phase == UCAD_PICK_MOVE || shell->pick_phase == UCAD_PICK_ERASE ||
        shell->pick_phase == UCAD_PICK_COPY || shell->pick_phase == UCAD_PICK_MIRROR ||
        shell->pick_phase == UCAD_PICK_ROTATE || shell->pick_phase == UCAD_PICK_TRIM_EDGES ||
        shell->pick_phase == UCAD_PICK_HATCH_OBJS) {
        double x = 0.0;
        double y = 0.0;
        int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
        if (got < 0) {
            reopen_pick(shell, point_fail(got));
            return 0;
        }
        if (got == 1) {
            if (shell->pick_phase == UCAD_PICK_JOIN) {
                ucad_line_select_click(drawing, x, y, 0.0, 0, 0);
            } else {
                ucad_entity_select_click(drawing, x, y, 0.0, 0, 0);
            }
            ucad_text_reveal_selection(shell, drawing);
            ucad_line_reveal_selection(shell, drawing);
            ucad_dim_reveal_selection(shell, drawing);
            remember_point(shell, x, y);
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        reopen_pick(shell, pick_prompt(shell));
        return 0;
    }
    if ((shell->pick_phase == UCAD_PICK_MOVE_BASE || shell->pick_phase == UCAD_PICK_COPY_BASE) &&
        (same_word(token, "d") || same_word(token, "displacement"))) {
        ucad_osnap_drop_point(shell);
        shell->pick_phase =
            shell->pick_phase == UCAD_PICK_COPY_BASE ? UCAD_PICK_COPY_DISP : UCAD_PICK_MOVE_DISP;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_COPY_SECOND && shell->copy_undo &&
        (same_word(token, "e") || same_word(token, "exit"))) {
        end_pick(shell, "Copy");
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_COPY_SECOND && (shell->copy_undo || shell->pick_line >= 0) &&
        (same_word(token, "u") || same_word(token, "undo"))) {
        int had = shell->copy_undo != NULL;
        undo_copy(shell, drawing);
        return had && shell->pick_phase == UCAD_PICK_COPY_SECOND;
    }
    if (shell->pick_phase == UCAD_PICK_MIRROR_ERASE) {
        if (same_word(token, "y") || same_word(token, "yes")) {
            finish_mirror(shell, drawing, 0);
            return 1;
        }
        if (same_word(token, "n") || same_word(token, "no")) {
            finish_mirror(shell, drawing, 1);
            return 1;
        }
        reopen_pick(shell, pick_prompt(shell));
        return 0;
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_SECOND && (same_word(token, "f") || same_word(token, "first"))) {
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_BREAK_FIRST;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_SECOND && token[0] == '@' && token[1] == 0) {
        return accept_break_point(shell, drawing, shell->pick_x, shell->pick_y);
    }
    int override = osnap_keyword(token);
    if (override && (shell->pick_phase == UCAD_PICK_BREAK_FIRST || shell->pick_phase == UCAD_PICK_BREAK_SECOND ||
                     placed_point_phase(shell) || dim_point_phase(shell))) {
        shell->osnap_override = override;
        reopen_pick(shell, pick_prompt(shell));
        return 1;
    }
    if (rotate_point_phase(shell)) {
        if (shell->pick_phase == UCAD_PICK_ROTATE_ANGLE && (same_word(token, "c") || same_word(token, "copy"))) {
            shell->rotate_copy = 1;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (shell->pick_phase == UCAD_PICK_ROTATE_ANGLE &&
            (same_word(token, "r") || same_word(token, "reference"))) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_ROTATE_REF;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        if (shell->pick_phase == UCAD_PICK_ROTATE_NEW && (same_word(token, "p") || same_word(token, "points"))) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_ROTATE_NEW1;
            reopen_pick(shell, pick_prompt(shell));
            return 1;
        }
        double number = 0.0;
        if ((shell->pick_phase == UCAD_PICK_ROTATE_ANGLE || shell->pick_phase == UCAD_PICK_ROTATE_REF ||
             shell->pick_phase == UCAD_PICK_ROTATE_NEW) &&
            circle_number(token, &number)) {
            if (shell->pick_phase == UCAD_PICK_ROTATE_REF) {
                shell->rotate_ref = number;
                ucad_osnap_drop_point(shell);
                shell->pick_phase = UCAD_PICK_ROTATE_NEW;
                reopen_pick(shell, pick_prompt(shell));
                return 1;
            }
            double applied = shell->pick_phase == UCAD_PICK_ROTATE_NEW ? number - shell->rotate_ref : number;
            finish_rotate(shell, drawing, applied);
            return 1;
        }
    }
    if (dim_feed_phase(shell)) {
        return handle_dim_token(shell, drawing, token);
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        reopen_pick(shell, point_fail(got));
        return 0;
    }
    if (got == 0 && (shell->pick_phase == UCAD_PICK_MOVE_SECOND || shell->pick_phase == UCAD_PICK_COPY_SECOND ||
                     shell->pick_phase == UCAD_PICK_MIRROR_SECOND)) {
        double dist = 0.0;
        int numbered = direct_length(drawing, token, &dist);
        if (numbered < 0) {
            reopen_pick(shell, "Drawing unit is unitless");
            return 0;
        }
        if (numbered == 1) {
            int placed = place_distance(shell, shell->pick_x, shell->pick_y, dist, &x, &y);
            if (placed == -3) {
                reopen_pick(shell, "Value must be positive and nonzero.");
                return 0;
            }
            if (placed == -2) {
                reopen_pick(shell, "Points are coincident.");
                return 0;
            }
            got = 1;
        }
    }
    if (got == 0) {
        reopen_pick(shell, "Point or option keyword required.");
        return 0;
    }
    if (move_point_phase(shell)) {
        return accept_move_point(shell, drawing, x, y);
    }
    if (copy_point_phase(shell)) {
        return accept_copy_point(shell, drawing, x, y);
    }
    if (mirror_point_phase(shell)) {
        return accept_mirror_point(shell, drawing, x, y);
    }
    if (rotate_point_phase(shell)) {
        return accept_rotate_point(shell, drawing, x, y);
    }
    return accept_break_point(shell, drawing, x, y);
}

static int text_has_token(const char *text)
{
    if (!text) {
        return 0;
    }
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    return *text != 0;
}

static void feed_pick(UcadShell *shell, UcadDrawing *drawing, const char *text)
{
    if (!drawing) {
        end_pick(shell, "No drawing");
        return;
    }
    if (line_is_osnap(text)) {
        int ok = feed_osnap_line(shell, text);
        char kept[320];
        snprintf(kept, sizeof kept, "%s", shell->status);
        if (shell->pick_phase != UCAD_PICK_NONE) {
            reopen_pick(shell, ok ? pick_prompt(shell) : kept);
        }
        return;
    }
    if (fillet_phase(shell)) {
        feed_fillet(shell, drawing, text);
        return;
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_OBJECT) {
        if (!text_has_token(text)) {
            end_pick(shell, "Ready");
        } else {
            reopen_pick(shell, "Select object:");
        }
        return;
    }
    if (shell->pick_phase == UCAD_PICK_DIM_TEXT) {
        const char *body = text ? text : "";
        while (*body == ' ' || *body == '\t') {
            body++;
        }
        size_t length = strlen(body);
        while (length > 0 && (body[length - 1] == ' ' || body[length - 1] == '\t')) {
            length--;
        }
        if (length > 63) {
            length = 63;
        }
        memcpy(shell->dim_text, body, length);
        shell->dim_text[length] = 0;
        dim_to_place(shell);
        return;
    }
    char token[256];
    const char *cursor = text ? text : "";
    int any = 0;
    int join = shell->pick_phase == UCAD_PICK_JOIN;
    int explode = shell->pick_phase == UCAD_PICK_EXPLODE;
    int moving = shell->pick_phase == UCAD_PICK_MOVE;
    int erasing = shell->pick_phase == UCAD_PICK_ERASE;
    int trimming_edges = shell->pick_phase == UCAD_PICK_TRIM_EDGES;
    int trimming = shell->pick_phase == UCAD_PICK_TRIM_OBJECT;
    int hatching = shell->pick_phase == UCAD_PICK_HATCH_POINT;
    int hatch_objs = shell->pick_phase == UCAD_PICK_HATCH_OBJS;
    int copying = shell->pick_phase == UCAD_PICK_COPY;
    int mirroring = shell->pick_phase == UCAD_PICK_MIRROR;
    int rotating = shell->pick_phase == UCAD_PICK_ROTATE;
    while (shell->pick_phase == UCAD_PICK_JOIN || shell->pick_phase == UCAD_PICK_EXPLODE ||
           shell->pick_phase == UCAD_PICK_MOVE || shell->pick_phase == UCAD_PICK_ERASE ||
           shell->pick_phase == UCAD_PICK_COPY || shell->pick_phase == UCAD_PICK_MIRROR ||
           shell->pick_phase == UCAD_PICK_ROTATE || shell->pick_phase == UCAD_PICK_TRIM_EDGES ||
           shell->pick_phase == UCAD_PICK_TRIM_OBJECT || shell->pick_phase == UCAD_PICK_HATCH_POINT ||
           shell->pick_phase == UCAD_PICK_HATCH_OBJS || move_point_phase(shell) || copy_point_phase(shell) ||
           mirror_point_phase(shell) || rotate_point_phase(shell) || dim_feed_phase(shell) ||
           shell->pick_phase == UCAD_PICK_MIRROR_ERASE || shell->pick_phase == UCAD_PICK_BREAK_FIRST ||
           shell->pick_phase == UCAD_PICK_BREAK_SECOND) {
        int took = take_token(cursor, token, sizeof token, &cursor);
        if (took == 0) {
            break;
        }
        any = 1;
        if (took < 0 || !handle_pick_token(shell, drawing, token)) {
            return;
        }
    }
    if (!any) {
        if (join) {
            finish_join(shell, drawing);
        } else if (explode) {
            finish_explode(shell, drawing);
        } else if (moving) {
            finish_move_select(shell, drawing);
        } else if (erasing) {
            finish_erase(shell, drawing);
        } else if (trimming_edges) {
            shell->trim_all = ucad_selection_model_count(drawing) <= 0;
            shell->pick_phase = UCAD_PICK_TRIM_OBJECT;
            reopen_pick(shell, pick_prompt(shell));
        } else if (trimming) {
            finish_trim(shell, drawing);
        } else if (hatching) {
            finish_hatch(shell);
        } else if (hatch_objs) {
            finish_hatch_select(shell, drawing);
        } else if (shell->pick_phase == UCAD_PICK_MOVE_BASE) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_MOVE_DISP;
            reopen_pick(shell, pick_prompt(shell));
        } else if (shell->pick_phase == UCAD_PICK_MOVE_SECOND) {
            apply_move(shell, drawing, shell->pick_x, shell->pick_y);
        } else if (shell->pick_phase == UCAD_PICK_MOVE_DISP) {
            apply_move(shell, drawing, 0.0, 0.0);
        } else if (copying) {
            finish_copy_select(shell, drawing);
        } else if (mirroring) {
            finish_mirror_select(shell, drawing);
        } else if (rotating) {
            finish_rotate_select(shell, drawing);
        } else if (shell->pick_phase == UCAD_PICK_COPY_BASE) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_COPY_DISP;
            reopen_pick(shell, pick_prompt(shell));
        } else if (shell->pick_phase == UCAD_PICK_COPY_SECOND) {
            if (shell->copy_undo) {
                end_pick(shell, "Copy");
            } else {
                apply_copy(shell, drawing, shell->pick_x, shell->pick_y, 0);
            }
        } else if (shell->pick_phase == UCAD_PICK_COPY_DISP) {
            apply_copy(shell, drawing, 0.0, 0.0, 0);
        } else if (shell->pick_phase == UCAD_PICK_MIRROR_ERASE) {
            finish_mirror(shell, drawing, 1);
        } else if (shell->pick_phase == UCAD_PICK_ROTATE_ANGLE) {
            finish_rotate(shell, drawing, 0.0);
        } else if (shell->pick_phase == UCAD_PICK_ROTATE_REF) {
            shell->rotate_ref = 0.0;
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_ROTATE_NEW;
            reopen_pick(shell, pick_prompt(shell));
        } else if (shell->pick_phase == UCAD_PICK_ROTATE_NEW) {
            finish_rotate(shell, drawing, -shell->rotate_ref);
        } else if (shell->pick_phase == UCAD_PICK_DIM_FIRST) {
            ucad_osnap_drop_point(shell);
            shell->pick_phase = UCAD_PICK_DIM_OBJECT;
            reopen_pick(shell, pick_prompt(shell));
        } else if (shell->pick_phase == UCAD_PICK_DIM_ANGLE) {
            shell->dim_angle = 0.0;
            shell->dim_lock = 2;
            dim_to_place(shell);
        } else if (shell->pick_phase == UCAD_PICK_DIM_ANGULAR) {
            ucad_osnap_drop_point(shell);
            shell->dim_radial = 3;
            shell->dim_lock = 0;
            shell->pick_line = 0;
            shell->pick_phase = UCAD_PICK_DIM_ANGULAR_VERTEX;
            reopen_pick(shell, pick_prompt(shell));
        } else if (shell->pick_phase != UCAD_PICK_NONE) {
            end_pick(shell, "Ready");
        }
        return;
    }
    if (shell->pick_phase != UCAD_PICK_NONE) {
        reopen_pick(shell, pick_prompt(shell));
    }
}

static void start_break(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    int line = ucad_selection_line(drawing);
    if (line >= 0) {
        shell->pick_line = line;
        shell->pick_phase = UCAD_PICK_BREAK_FIRST;
        reopen_pick(shell, pick_prompt(shell));
        if (argument && argument[0]) {
            feed_pick(shell, drawing, argument);
        }
        return;
    }
    shell->pick_line = -1;
    shell->pick_phase = UCAD_PICK_BREAK_OBJECT;
    reopen_pick(shell, pick_prompt(shell));
}

static int break_point_phase(const UcadShell *shell)
{
    return shell->pick_phase == UCAD_PICK_BREAK_FIRST || shell->pick_phase == UCAD_PICK_BREAK_SECOND;
}

static double select_pad(const UcadView *view)
{
    if (!view || !(view->pixels_per_unit > 0.0) || !isfinite(view->pixels_per_unit)) {
        return 0.0;
    }
    return 10.0 / view->pixels_per_unit;
}

static void clear_text_run(UcadShell *shell)
{
    shell->text_phase = 0;
    shell->text_fit = 0;
    shell->text_count = 0;
    shell->text_body_len = 0;
    shell->text_body[0] = 0;
}

static void note_text(UcadShell *shell, const char *status)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static void reopen_text(UcadShell *shell)
{
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    ucad_text_prompt(shell, shell->status, sizeof shell->status);
}

static void end_text(UcadShell *shell, const char *status)
{
    clear_text_run(shell);
    ucad_osnap_drop_point(shell);
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
}

static int text_only_space(const char *text)
{
    if (!text) {
        return 1;
    }
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    return *text == 0;
}

static int justify_token(const char *token, int *align_h, int *align_v)
{
    if (same_word(token, "tl")) {
        *align_h = 0;
        *align_v = 3;
        return 1;
    }
    if (same_word(token, "tc")) {
        *align_h = 1;
        *align_v = 3;
        return 1;
    }
    if (same_word(token, "tr")) {
        *align_h = 2;
        *align_v = 3;
        return 1;
    }
    if (same_word(token, "ml")) {
        *align_h = 0;
        *align_v = 2;
        return 1;
    }
    if (same_word(token, "mc") || same_word(token, "middle") || same_word(token, "m")) {
        *align_h = 1;
        *align_v = 2;
        return 1;
    }
    if (same_word(token, "mr")) {
        *align_h = 2;
        *align_v = 2;
        return 1;
    }
    if (same_word(token, "bl") || same_word(token, "left") || same_word(token, "l")) {
        *align_h = 0;
        *align_v = 0;
        return 1;
    }
    if (same_word(token, "bc") || same_word(token, "center") || same_word(token, "c")) {
        *align_h = 1;
        *align_v = 0;
        return 1;
    }
    if (same_word(token, "br") || same_word(token, "right") || same_word(token, "r")) {
        *align_h = 2;
        *align_v = 0;
        return 1;
    }
    return 0;
}

static void shift_text_line(UcadShell *shell, double rotation_deg, double height, int fitted)
{
    double theta = rotation_deg * (k_pi / 180.0);
    if (fitted) {
        double dx = shell->text_x2 - shell->text_x;
        double dy = shell->text_y2 - shell->text_y;
        if (dx * dx + dy * dy > 1.0e-18) {
            theta = atan2(dy, dx);
        }
    }
    double step = height * 5.0 / 3.0;
    double down_x = sin(theta);
    double down_y = -cos(theta);
    shell->text_x += down_x * step;
    shell->text_y += down_y * step;
    shell->text_x2 += down_x * step;
    shell->text_y2 += down_y * step;
}

static int place_text_entity(UcadShell *shell, UcadDrawing *drawing, const char *string, int mtext)
{
    double height = ucad_text_place_height(drawing);
    int fitted = !mtext && (shell->text_fit == 3 || shell->text_fit == 5);
    int align_h = fitted ? shell->text_fit : drawing->text_align_h;
    int align_v = fitted ? 0 : drawing->text_align_v;
    if (mtext && (align_h < 0 || align_h > 2)) {
        align_h = 0;
    }
    double x = shell->text_x;
    double y = shell->text_y;
    double x2 = shell->text_x2;
    double y2 = shell->text_y2;
    double rotation = drawing->text_rotation;
    double width = 0.0;
    if (fitted) {
        rotation = atan2(y2 - y, x2 - x) * (180.0 / k_pi);
    } else if (mtext) {
        width = drawing->text_width;
        if (!isfinite(width) || width < 0.0) {
            width = 0.0;
        }
        x2 = x;
        y2 = y;
    } else if (align_h != 0 || align_v != 0) {
        x2 = x;
        y2 = y;
    }
    return ucad_drawing_add_text(drawing, x, y, x2, y2, height, rotation, align_h, align_v, drawing->text_style,
                                 mtext, width, string);
}

static int accept_text_point(UcadShell *shell, UcadDrawing *drawing, double x, double y)
{
    (void)drawing;
    if (shell->text_phase == UCAD_TEXT_PHASE_SECOND) {
        double dx = x - shell->text_x;
        double dy = y - shell->text_y;
        if (!(dx * dx + dy * dy > 1.0e-18)) {
            note_text(shell, "Points are coincident.");
            return 0;
        }
        shell->text_x2 = x;
        shell->text_y2 = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->text_phase = UCAD_TEXT_PHASE_LINE;
        reopen_text(shell);
        return 1;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_INSERT) {
        shell->text_x = x;
        shell->text_y = y;
        shell->text_x2 = x;
        shell->text_y2 = y;
        remember_point(shell, x, y);
        ucad_osnap_drop_point(shell);
        shell->text_phase = UCAD_TEXT_PHASE_BODY;
        reopen_text(shell);
        return 1;
    }
    if (shell->text_phase != UCAD_TEXT_PHASE_START) {
        return 0;
    }
    shell->text_x = x;
    shell->text_y = y;
    shell->text_x2 = x;
    shell->text_y2 = y;
    remember_point(shell, x, y);
    ucad_osnap_drop_point(shell);
    if (shell->text_fit == 3 || shell->text_fit == 5) {
        shell->text_phase = UCAD_TEXT_PHASE_SECOND;
    } else {
        shell->text_phase = UCAD_TEXT_PHASE_LINE;
    }
    reopen_text(shell);
    return 1;
}

static void accept_text_line(UcadShell *shell, UcadDrawing *drawing, const char *line)
{
    char body[4096];
    const char *text = line ? line : "";
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    size_t raw = strlen(text);
    while (raw > 0 && (text[raw - 1] == ' ' || text[raw - 1] == '\t')) {
        raw--;
    }
    if (raw >= 2 && ((text[0] == '"' && text[raw - 1] == '"') || (text[0] == '\'' && text[raw - 1] == '\''))) {
        text++;
        raw -= 2;
    }
    if (raw == 0) {
        if (shell->text_phase == UCAD_TEXT_PHASE_BODY && shell->text_body_len > 0) {
            if (!place_text_entity(shell, drawing, shell->text_body, 1)) {
                end_text(shell, "Out of memory");
                return;
            }
            end_text(shell, "Text");
            return;
        }
        if (shell->text_phase == UCAD_TEXT_PHASE_LINE && shell->text_count > 0) {
            end_text(shell, "Text");
            return;
        }
        end_text(shell, "Ready");
        return;
    }
    if (raw >= sizeof body) {
        note_text(shell, "Text is too long");
        return;
    }
    memcpy(body, text, raw);
    body[raw] = 0;
    if (shell->text_phase == UCAD_TEXT_PHASE_BODY) {
        int extra = (int)raw;
        int need = extra + (shell->text_body_len > 0 ? 1 : 0);
        if (shell->text_body_len + need >= (int)sizeof shell->text_body) {
            note_text(shell, "Text is too long");
            return;
        }
        if (shell->text_body_len > 0) {
            shell->text_body[shell->text_body_len++] = '\n';
        }
        memcpy(shell->text_body + shell->text_body_len, body, (size_t)extra);
        shell->text_body_len += extra;
        shell->text_body[shell->text_body_len] = 0;
        reopen_text(shell);
        return;
    }
    if (!place_text_entity(shell, drawing, body, 0)) {
        end_text(shell, "Out of memory");
        return;
    }
    shell->text_count++;
    shift_text_line(shell, drawing->text_rotation, ucad_text_place_height(drawing),
                    shell->text_fit == 3 || shell->text_fit == 5);
    reopen_text(shell);
}

static int handle_text_token(UcadShell *shell, UcadDrawing *drawing, const char *token)
{
    if (shell->text_phase == UCAD_TEXT_PHASE_JUST) {
        int align_h = 0;
        int align_v = 0;
        if (!justify_token(token, &align_h, &align_v) || !ucad_text_set_just(drawing, align_h, align_v)) {
            note_text(shell, "Unknown justification");
            return 0;
        }
        shell->text_phase = UCAD_TEXT_PHASE_START;
        shell->text_fit = 0;
        return 1;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_START && shell->text_fit == 0) {
        if (same_word(token, "j") || same_word(token, "justify")) {
            shell->text_phase = UCAD_TEXT_PHASE_JUST;
            return 1;
        }
        if (same_word(token, "a") || same_word(token, "align") || same_word(token, "aligned")) {
            shell->text_fit = 3;
            return 1;
        }
        if (same_word(token, "f") || same_word(token, "fit")) {
            shell->text_fit = 5;
            return 1;
        }
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(drawing, token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        note_text(shell, point_fail(got));
        return 0;
    }
    if (got == 0) {
        if (shell->text_phase == UCAD_TEXT_PHASE_START && shell->text_fit == 0) {
            note_text(shell, "Point or option keyword required.");
        } else {
            note_text(shell, "Invalid point.");
        }
        return 0;
    }
    return accept_text_point(shell, drawing, x, y);
}

static void answer_text(UcadShell *shell, UcadDrawing *drawing, const char *line)
{
    if (!drawing) {
        end_text(shell, "No drawing");
        return;
    }
    const char *rest = line ? line : "";
    if (shell->text_phase == UCAD_TEXT_PHASE_LINE || shell->text_phase == UCAD_TEXT_PHASE_BODY) {
        accept_text_line(shell, drawing, rest);
        return;
    }
    int consumed = 0;
    for (;;) {
        if (shell->text_phase == 0) {
            return;
        }
        char token[256];
        const char *next = rest;
        int took = take_token(rest, token, sizeof token, &next);
        if (took == 0) {
            if (!consumed) {
                end_text(shell, shell->text_count > 0 ? "Text" : "Ready");
            } else {
                reopen_text(shell);
            }
            return;
        }
        if (took < 0) {
            note_text(shell, "Text is too long");
            return;
        }
        rest = next;
        consumed = 1;
        if (!handle_text_token(shell, drawing, token)) {
            return;
        }
        if (shell->text_phase == UCAD_TEXT_PHASE_LINE || shell->text_phase == UCAD_TEXT_PHASE_BODY) {
            if (text_only_space(rest)) {
                reopen_text(shell);
                return;
            }
            accept_text_line(shell, drawing, rest);
            return;
        }
    }
}

static void start_text_command(UcadShell *shell, UcadDrawing *drawing, const char *argument, int mtext)
{
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    ucad_shell_show_text(shell);
    shell->text_fit = 0;
    shell->text_count = 0;
    shell->text_body_len = 0;
    shell->text_body[0] = 0;
    shell->text_phase = mtext ? UCAD_TEXT_PHASE_INSERT : UCAD_TEXT_PHASE_START;
    ucad_osnap_drop_point(shell);
    reopen_text(shell);
    if (argument && argument[0]) {
        answer_text(shell, drawing, argument);
    }
}

void ucad_shell_select_press(UcadShell *shell, UcadDrawing *drawing, double sx, double sy)
{
    if (!shell || !drawing || shell->draw_mode != UCAD_DRAW_NONE || shell->label_phase != 0 || shell->label_drag ||
        shell->text_phase == UCAD_TEXT_PHASE_LINE || shell->text_phase == UCAD_TEXT_PHASE_BODY ||
        shell->text_phase == UCAD_TEXT_PHASE_JUST) {
        return;
    }
    shell->sel_down = 1;
    shell->sel_dragging = 0;
    shell->sel_x0 = (float)sx;
    shell->sel_y0 = (float)sy;
    shell->sel_x1 = (float)sx;
    shell->sel_y1 = (float)sy;
}

void ucad_shell_select_move(UcadShell *shell, double sx, double sy)
{
    if (!shell || !shell->sel_down) {
        return;
    }
    shell->sel_x1 = (float)sx;
    shell->sel_y1 = (float)sy;
    float dx = shell->sel_x1 - shell->sel_x0;
    float dy = shell->sel_y1 - shell->sel_y0;
    if (dx * dx + dy * dy >= 16.0f) {
        shell->sel_dragging = 1;
    }
}

void ucad_shell_select_release(UcadShell *shell, UcadDrawing *drawing, const UcadView *view, UcadViewport viewport,
                               double sx, double sy, int shift)
{
    if (!shell || !shell->sel_down) {
        return;
    }
    shell->sel_x1 = (float)sx;
    shell->sel_y1 = (float)sy;
    float moved_x = shell->sel_x1 - shell->sel_x0;
    float moved_y = shell->sel_y1 - shell->sel_y0;
    if (moved_x * moved_x + moved_y * moved_y >= 16.0f) {
        shell->sel_dragging = 1;
    }
    int dragging = shell->sel_dragging;
    float x0 = shell->sel_x0;
    float y0 = shell->sel_y0;
    float x1 = shell->sel_x1;
    float y1 = shell->sel_y1;
    shell->sel_down = 0;
    shell->sel_dragging = 0;
    if (!drawing || !view) {
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_START || shell->text_phase == UCAD_TEXT_PHASE_SECOND ||
        shell->text_phase == UCAD_TEXT_PHASE_INSERT) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        int have_from = shell->text_phase == UCAD_TEXT_PHASE_SECOND;
        UcadSnap snap;
        ucad_osnap_track(shell, drawing, view->pixels_per_unit, shell->text_x, shell->text_y, have_from, wx, wy);
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, shell->text_x, shell->text_y, have_from, wx, wy,
                          &snap);
        if (!snap.use) {
            ucad_shell_snap_miss(shell);
            return;
        }
        accept_text_point(shell, drawing, snap.x, snap.y);
        return;
    }
    if (break_point_phase(shell)) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        UcadSnap snap;
        ucad_osnap_track(shell, drawing, view->pixels_per_unit, shell->pick_x, shell->pick_y,
                         shell->pick_phase == UCAD_PICK_BREAK_SECOND, wx, wy);
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, shell->pick_x, shell->pick_y,
                          shell->pick_phase == UCAD_PICK_BREAK_SECOND, wx, wy, &snap);
        if (!snap.use) {
            ucad_shell_snap_miss(shell);
            return;
        }
        accept_break_point(shell, drawing, snap.x, snap.y);
        return;
    }
    if (placed_point_phase(shell)) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        double from_x = 0.0;
        double from_y = 0.0;
        int second = band_second(shell, &from_x, &from_y);
        UcadSnap snap;
        ucad_osnap_track(shell, drawing, view->pixels_per_unit, from_x, from_y, second, wx, wy);
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, from_x, from_y, second, wx, wy, &snap);
        if (!snap.use) {
            ucad_shell_snap_miss(shell);
            return;
        }
        if (move_point_phase(shell)) {
            accept_move_point(shell, drawing, snap.x, snap.y);
        } else if (copy_point_phase(shell)) {
            accept_copy_point(shell, drawing, snap.x, snap.y);
        } else if (rotate_point_phase(shell)) {
            accept_rotate_point(shell, drawing, snap.x, snap.y);
        } else {
            accept_mirror_point(shell, drawing, snap.x, snap.y);
        }
        return;
    }
    if (shell->pick_phase == UCAD_PICK_FILLET_RADIUS || shell->pick_phase == UCAD_PICK_FILLET_TRIM) {
        return;
    }
    if (fillet_object_phase(shell)) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        int hit = ucad_entity_at(drawing, wx, wy, select_pad(view));
        accept_fillet_hit(shell, drawing, hit, wx, wy, shift);
        return;
    }
    if (shell->pick_phase == UCAD_PICK_BREAK_OBJECT) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        int hit = ucad_line_at(drawing, wx, wy, select_pad(view));
        if (hit < 0) {
            reopen_pick(shell, "No line");
            return;
        }
        ucad_selection_clear(drawing);
        ucad_line_select_click(drawing, wx, wy, select_pad(view), 0, 0);
        shell->pick_line = hit;
        UcadSnap snap;
        ucad_osnap_track(shell, drawing, view->pixels_per_unit, wx, wy, 0, wx, wy);
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, wx, wy, 0, wx, wy, &snap);
        double bx = snap.use ? snap.x : wx;
        double by = snap.use ? snap.y : wy;
        shell->pick_x = bx;
        shell->pick_y = by;
        remember_point(shell, bx, by);
        ucad_osnap_drop_point(shell);
        shell->pick_phase = UCAD_PICK_BREAK_SECOND;
        reopen_pick(shell, pick_prompt(shell));
        return;
    }
    if (shell->pick_phase == UCAD_PICK_TRIM_OBJECT) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        if (accept_trim_pick(shell, drawing, wx, wy, select_pad(view)) && shell->pick_phase != UCAD_PICK_NONE) {
            reopen_pick(shell, pick_prompt(shell));
        }
        return;
    }
    if (shell->pick_phase == UCAD_PICK_HATCH_POINT) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        accept_hatch_point(shell, drawing, wx, wy);
        return;
    }
    if (shell->pick_phase == UCAD_PICK_DIM_TEXT) {
        return;
    }
    if (shell->pick_phase == UCAD_PICK_DIM_OBJECT) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        accept_dim_object(shell, drawing, wx, wy, select_pad(view));
        return;
    }
    if (shell->pick_phase == UCAD_PICK_DIM_RADIUS || shell->pick_phase == UCAD_PICK_DIM_DIAMETER ||
        shell->pick_phase == UCAD_PICK_DIM_ANGULAR || shell->pick_phase == UCAD_PICK_DIM_ANGULAR_LINE) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        if (shell->pick_phase == UCAD_PICK_DIM_RADIUS) {
            accept_dim_radius(shell, drawing, wx, wy, select_pad(view));
        } else if (shell->pick_phase == UCAD_PICK_DIM_DIAMETER) {
            accept_dim_diameter(shell, drawing, wx, wy, select_pad(view));
        } else {
            accept_dim_angular(shell, drawing, wx, wy, select_pad(view));
        }
        return;
    }
    if (dim_point_phase(shell)) {
        if (dragging) {
            return;
        }
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
        double from_x = 0.0;
        double from_y = 0.0;
        int second = 0;
        dim_from_point(shell, &from_x, &from_y, &second);
        UcadSnap snap;
        ucad_osnap_track(shell, drawing, view->pixels_per_unit, from_x, from_y, second, wx, wy);
        ucad_snap_resolve(drawing, shell, view->pixels_per_unit, from_x, from_y, second, wx, wy, &snap);
        if (!snap.use) {
            ucad_shell_snap_miss(shell);
            return;
        }
        accept_dim_point(shell, drawing, snap.x, snap.y);
        return;
    }
    if (shell->pick_phase != UCAD_PICK_NONE && shell->pick_phase != UCAD_PICK_JOIN &&
        shell->pick_phase != UCAD_PICK_EXPLODE && shell->pick_phase != UCAD_PICK_MOVE &&
        shell->pick_phase != UCAD_PICK_ERASE && shell->pick_phase != UCAD_PICK_TRIM_EDGES &&
        shell->pick_phase != UCAD_PICK_HATCH_OBJS && shell->pick_phase != UCAD_PICK_COPY &&
        shell->pick_phase != UCAD_PICK_MIRROR && shell->pick_phase != UCAD_PICK_ROTATE) {
        return;
    }
    if (dragging) {
        double wx0 = 0.0;
        double wy0 = 0.0;
        double wx1 = 0.0;
        double wy1 = 0.0;
        ucad_view_screen_to_world(view, viewport, x0, y0, &wx0, &wy0);
        ucad_view_screen_to_world(view, viewport, x1, y1, &wx1, &wy1);
        ucad_lines_select_box(drawing, wx0, wy0, wx1, wy1, x1 < x0, shift);
        ucad_text_reveal_selection(shell, drawing);
        ucad_line_reveal_selection(shell, drawing);
        ucad_dim_reveal_selection(shell, drawing);
        return;
    }
    double wx = 0.0;
    double wy = 0.0;
    ucad_view_screen_to_world(view, viewport, x1, y1, &wx, &wy);
    if (shell->pick_phase == UCAD_PICK_JOIN) {
        ucad_line_select_click(drawing, wx, wy, select_pad(view), shift, 0);
    } else {
        ucad_entity_select_click(drawing, wx, wy, select_pad(view), shift, shell->pick_phase == UCAD_PICK_NONE);
    }
    ucad_text_reveal_selection(shell, drawing);
    ucad_line_reveal_selection(shell, drawing);
    ucad_dim_reveal_selection(shell, drawing);
}

void ucad_shell_escape(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell) {
        return;
    }
    int had = drawing && ucad_selection_model_count(drawing) > 0;
    ucad_selection_clear(drawing);
    int result = ucad_shell_key(shell, UCAD_KEY_ESCAPE, 1);
    if (had && result == UCAD_SHELL_IGNORED) {
        snprintf(shell->status, sizeof shell->status, "*Cancel*");
    }
}

static int load_drawing_file(UcadShell *shell, UcadDrawing *drawing, UcadView *view, UcadTuning *tune, float view_w,
                             float view_h, const char *argument)
{
    UcadView *live = view;
    UcadDrawing *target = drawing;
    int added = -1;
    if (shell->docs && shell->docs->count > 0) {
        int blank = target && !target->modified && !target->name[0] && ucad_drawing_model_count(target) == 0;
        if (!blank) {
            added = ucad_docs_add(shell->docs);
            if (added < 0) {
                snprintf(shell->status, sizeof shell->status, "Too many drawings");
                return 0;
            }
            shell->docs->active = added;
            target = &shell->docs->items[added].drawing;
            live = &shell->docs->items[added].view;
        } else if (shell->docs->active >= 0 && shell->docs->active < shell->docs->count) {
            live = &shell->docs->items[shell->docs->active].view;
        }
    } else if (!target) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return 0;
    }
    char dest[512];
    if (!expand_user_path(argument, dest, sizeof dest)) {
        if (added >= 0) {
            ucad_docs_close(shell->docs, added);
        }
        snprintf(shell->status, sizeof shell->status, "Cannot open %s", argument);
        return 0;
    }
    if (!path_readable(dest) && !path_is_dxf(dest)) {
        char with_dxf[512];
        snprintf(with_dxf, sizeof with_dxf, "%s", dest);
        if (ensure_dxf_extension(with_dxf, sizeof with_dxf) && strcmp(with_dxf, dest) != 0) {
            snprintf(dest, sizeof dest, "%s", with_dxf);
        }
    }
    char error[512];
    if (!ucad_dxf_load(target, dest, error, sizeof error)) {
        if (added >= 0) {
            ucad_docs_close(shell->docs, added);
        }
        snprintf(shell->status, sizeof shell->status, "%s", error);
        return 0;
    }
    target->modified = 0;
    /* The card stays open, so Format and Save as follow the file that loaded. */
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] != UCAD_CARD_FILE) {
            continue;
        }
        shell->file_binary = target->dxf_binary ? 1 : 0;
        set_file_text(shell->file_save_text, sizeof shell->file_save_text, &shell->file_save_len,
                      &shell->file_save_caret, target->path);
        break;
    }
    ucad_drawing_fit_view(live, tune, target, view_w, view_h);
    ucad_drawing_status(target, shell->status, sizeof shell->status);
    ucad_shell_show_style(shell);
    return 1;
}

int ucad_file_commit(UcadShell *shell, UcadDrawing *drawing, UcadView *view, UcadTuning *tune, float view_w,
                     float view_h)
{
    if (!shell) {
        return 0;
    }
    int saving = shell->file_edit == UCAD_FILE_SAVE || shell->file_edit == UCAD_FILE_TAGS;
    const char *path = saving ? shell->file_save_text : shell->file_open_text;
    if (!path[0]) {
        snprintf(shell->status, sizeof shell->status, "No file name");
        return 0;
    }
    UcadDrawing *target = active_drawing(shell, drawing);
    if (!saving) {
        int opened = load_drawing_file(shell, target, view, tune, view_w, view_h, path);
        if (opened) {
            shell->file_edit = 0;
        }
        return opened;
    }
    int saved = save_drawing(shell, target, path, shell->file_binary, 1, NULL);
    if (saved) {
        note_file_tags(shell, target && target->path[0] ? target->path : path);
        shell->file_edit = 0;
    }
    return saved;
}

static void report_convert(UcadShell *shell, const char *verb, const char *path, int comments)
{
    const char *base = path_base(path);
    if (comments == 1) {
        snprintf(shell->status, sizeof shell->status, "%s %s (1 comment omitted)", verb, base);
    } else if (comments > 1) {
        snprintf(shell->status, sizeof shell->status, "%s %s (%d comments omitted)", verb, base, comments);
    } else {
        snprintf(shell->status, sizeof shell->status, "%s %s", verb, base);
    }
}

static void command_dxfcvt(UcadShell *shell, int argc, char **argv)
{
    const char *usage = "dxfcvt bin <src> <dst>";
    if (argc < 2) {
        snprintf(shell->status, sizeof shell->status, "%s", usage);
        return;
    }
    char mode[16];
    snprintf(mode, sizeof mode, "%s", argv[1]);
    for (char *p = mode; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    int check_only = strcmp(mode, "check") == 0;
    int to_binary = strcmp(mode, "bin") == 0;
    int to_ascii = strcmp(mode, "ascii") == 0;
    int with_check = 0;
    if (!check_only && !to_binary && !to_ascii) {
        snprintf(shell->status, sizeof shell->status, "%s", usage);
        return;
    }
    if (check_only) {
        if (argc != 3) {
            snprintf(shell->status, sizeof shell->status, "%s", usage);
            return;
        }
    } else if (argc == 5) {
        char extra[16];
        snprintf(extra, sizeof extra, "%s", argv[4]);
        for (char *p = extra; *p; p++) {
            *p = (char)tolower((unsigned char)*p);
        }
        if (strcmp(extra, "check") != 0) {
            snprintf(shell->status, sizeof shell->status, "%s", usage);
            return;
        }
        with_check = 1;
    } else if (argc != 4) {
        snprintf(shell->status, sizeof shell->status, "%s", usage);
        return;
    }
    char src[512];
    if (!ucad_path_expand(argv[2], src, sizeof src)) {
        snprintf(shell->status, sizeof shell->status, "Cannot open %s", argv[2]);
        return;
    }
    if (check_only) {
        int binary = 0;
        if (!ucad_dxf_is_binary(src, &binary)) {
            snprintf(shell->status, sizeof shell->status, "Cannot open %s", src);
            return;
        }
        char chk[520];
        int wrote = snprintf(chk, sizeof chk, "%s.chk", src);
        if (wrote < 0 || (size_t)wrote >= sizeof chk) {
            snprintf(shell->status, sizeof shell->status, "Cannot write %s", src);
            return;
        }
        int comments = 0;
        char error[512];
        int ok = ucad_dxf_convert(src, chk, binary ? 0 : 1, 1, &comments, error, sizeof error);
        remove(chk);
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "%s", error[0] ? error : "Cannot read DXF");
            return;
        }
        report_convert(shell, "Checked", src, comments);
        return;
    }
    char dst[512];
    if (!ucad_path_expand(argv[3], dst, sizeof dst)) {
        snprintf(shell->status, sizeof shell->status, "Cannot write %s", argv[3]);
        return;
    }
    int comments = 0;
    char error[512];
    if (!ucad_dxf_convert(src, dst, to_binary, with_check, &comments, error, sizeof error)) {
        snprintf(shell->status, sizeof shell->status, "%s", error[0] ? error : "Cannot read DXF");
        return;
    }
    report_convert(shell, "Converted", dst, comments);
}

void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale,
                       UcadDrawing *drawing, float view_w, float view_h)
{
    char buffer[sizeof shell->command];
    memcpy(buffer, shell->command, sizeof buffer);
    int drawing_command = shell->draw_mode != UCAD_DRAW_NONE;
    int closing = shell->close_phase != 0;
    int filing = shell->file_phase != 0;
    int deleting = shell->layer_delete_phase != 0;
    int units_prompting = shell->units_phase != 0;
    int label_text = shell->label_phase == 2;
    int texting = shell->text_phase != 0;
    int picking = shell->pick_phase != UCAD_PICK_NONE;
    if (shell->label_phase == 1) {
        shell->label_phase = 0;
        shell->label_line = -1;
        shell->label_drag = 0;
    }
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;

    if (!drawing_command && !closing && !filing && !deleting && !label_text && !units_prompting && !picking &&
        !texting) {
        int any = 0;
        for (const char *scan = buffer; *scan; scan++) {
            if (!isspace((unsigned char)*scan)) {
                any = 1;
                break;
            }
        }
        if (any) {
            memcpy(shell->last_command, buffer, sizeof shell->last_command);
            shell->last_command[sizeof shell->last_command - 1] = 0;
            shell->last_len = (int)strlen(shell->last_command);
            remember_history(shell, shell->last_command);
        }
    }
    shell->history_browse = -1;

    if (filing) {
        answer_file(shell, drawing, buffer);
        return;
    }
    if (closing) {
        answer_close(shell, drawing, buffer);
        return;
    }
    if (deleting) {
        answer_layer_delete(shell, drawing, buffer);
        return;
    }
    if (units_prompting) {
        answer_units(shell, drawing, buffer);
        return;
    }
    if (label_text) {
        answer_label(shell, drawing, buffer);
        return;
    }
    if (texting) {
        answer_text(shell, drawing, buffer);
        return;
    }
    if (picking) {
        feed_pick(shell, drawing, buffer);
        return;
    }

    if (drawing_command) {
        if (!drawing) {
            end_draw(shell, "No drawing");
            return;
        }
        feed_draw(shell, drawing, buffer);
        return;
    }

    char argument[sizeof buffer];
    command_argument(buffer, argument, sizeof argument);
    char *argv[8];
    int argc = tokenize(buffer, argv, 8);
    if (argc == 0) {
        snprintf(shell->status, sizeof shell->status, "Ready");
        return;
    }
    for (char *p = argv[0]; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    if (strcmp(argv[0], "help") == 0) {
        snprintf(shell->status, sizeof shell->status,
                 "help  -units  layer  laydel <name>  label  units  ltype <name>  lweight <mm|default>  line <x,y>... circle  rect <x,y> <x,y>  snap <n|on|off>  osnap <modes|on|off>  new <file>  open <file>  save <file>  close  bd <n>  zoom <%%|e|extents>  ppu <n>  pan <x> <y>  smooth <sec>  sens <n>  zoomfactor <n>  gain <n>  trackpad");
        return;
    }
    if (strcmp(argv[0], "units") == 0) {
        ucad_shell_show_units(shell);
        snprintf(shell->status, sizeof shell->status, "Drawing Units");
        return;
    }
    if (strcmp(argv[0], "settings") == 0) {
        ucad_shell_show_settings(shell);
        snprintf(shell->status, sizeof shell->status, "Global settings");
        return;
    }
    if (strcmp(argv[0], "settingsglobalsave") == 0 || strcmp(argv[0], "sgs") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        ucad_config_save_global(shell, drawing, NULL, shell->status, sizeof shell->status);
        return;
    }
    if (strcmp(argv[0], "settingsprojectsave") == 0 || strcmp(argv[0], "sps") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        ucad_config_save_project(shell, drawing, shell->status, sizeof shell->status);
        return;
    }
    if (strcmp(argv[0], "settingsglobalload") == 0 || strcmp(argv[0], "sgl") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        ucad_config_load_global(shell, drawing, shell->status, sizeof shell->status);
        return;
    }
    if (strcmp(argv[0], "settingsprojectload") == 0 || strcmp(argv[0], "spl") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        ucad_config_load_project(shell, drawing, shell->status, sizeof shell->status);
        return;
    }
    if (strcmp(argv[0], "hatch") == 0) {
        start_hatch(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "-units") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        shell->units_phase = 1;
        units_ask(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "layer") == 0 || strcmp(argv[0], "la") == 0) {
        ucad_shell_show_layers(shell, drawing);
        snprintf(shell->status, sizeof shell->status, "Layers");
        return;
    }
    if (strcmp(argv[0], "laydel") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        if (!argument[0]) {
            ask_layer_name(shell, drawing);
            return;
        }
        if (strcmp(argument, "?") == 0) {
            list_layer_names(shell, drawing);
            return;
        }
        int index = ucad_layer_find(drawing, argument);
        if (index < 0) {
            snprintf(shell->status, sizeof shell->status, "Cannot find layer %s", argument);
            return;
        }
        perform_layer_delete(shell, drawing, index, 0);
        return;
    }
    if (strcmp(argv[0], "lstyle") == 0) {
        ucad_lstyle_command(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "dstyle") == 0) {
        ucad_dstyle_command(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "dxfcvt") == 0) {
        command_dxfcvt(shell, argc, argv);
        return;
    }
    if (strcmp(argv[0], "ltype") == 0 || strcmp(argv[0], "linetype") == 0) {
        if (!drawing || !drawing->layers || drawing->layer_count <= 0) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        int layer = drawing->current_layer;
        if (layer < 0 || layer >= drawing->layer_count) {
            layer = 0;
        }
        if (argc >= 2) {
            if (!ucad_layer_set_ltype(drawing, layer, argv[1])) {
                snprintf(shell->status, sizeof shell->status, "Unknown linetype %s", argv[1]);
                return;
            }
        }
        char shown[256];
        ucad_layer_ltype_text(drawing, layer, shown, sizeof shown);
        snprintf(shell->status, sizeof shell->status, "Linetype %s", shown);
        return;
    }
    if (strcmp(argv[0], "lweight") == 0) {
        if (!drawing || !drawing->layers || drawing->layer_count <= 0) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        int layer = drawing->current_layer;
        if (layer < 0 || layer >= drawing->layer_count) {
            layer = 0;
        }
        if (argc >= 2) {
            char which[64];
            snprintf(which, sizeof which, "%s", argv[1]);
            for (char *p = which; *p; p++) {
                *p = (char)tolower((unsigned char)*p);
            }
            int hundredths = -3;
            int ok = 0;
            if (strcmp(which, "default") == 0) {
                ok = 1;
            } else {
                char *end = NULL;
                double mm = strtod(which, &end);
                if (end && end != which && *end == 0 && isfinite(mm) && mm >= 0.0) {
                    hundredths = (int)nearbyint(mm * 100.0);
                    ok = 1;
                }
            }
            if (!ok || !ucad_layer_set_lineweight(drawing, layer, hundredths)) {
                snprintf(shell->status, sizeof shell->status, "Invalid lineweight");
                return;
            }
        }
        char shown[64];
        ucad_lineweight_text(drawing->layers[layer].lineweight, shown, sizeof shown);
        snprintf(shell->status, sizeof shell->status, "Lineweight %s", shown);
        return;
    }
    if (strcmp(argv[0], "label") == 0) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        shell->label_phase = 1;
        shell->label_line = -1;
        shell->label_drag = 0;
        snprintf(shell->status, sizeof shell->status, "Select a line:");
        return;
    }
    if (strcmp(argv[0], "join") == 0) {
        start_join(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "erase") == 0 || strcmp(argv[0], "e") == 0) {
        start_erase(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "trim") == 0 || strcmp(argv[0], "tr") == 0) {
        start_trim(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "explode") == 0 || strcmp(argv[0], "x") == 0) {
        start_explode(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "fillet") == 0 || strcmp(argv[0], "f") == 0) {
        start_fillet(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "break") == 0 || strcmp(argv[0], "br") == 0) {
        start_break(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "move") == 0 || strcmp(argv[0], "m") == 0) {
        start_move(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "mtext") == 0) {
        start_text_command(shell, drawing, argument, 1);
        return;
    }
    if (strcmp(argv[0], "copy") == 0 || strcmp(argv[0], "co") == 0 || strcmp(argv[0], "cp") == 0) {
        start_copy(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "mirror") == 0 || strcmp(argv[0], "mi") == 0) {
        start_mirror(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "rotate") == 0) {
        start_rotate(shell, drawing, argument);
        return;
    }
    if (strcmp(argv[0], "dimlinear") == 0) {
        start_dimlinear(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "dimradius") == 0) {
        start_dimradius(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "dimdiameter") == 0) {
        start_dimdiameter(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "dimangular") == 0) {
        start_dimangular(shell, drawing);
        return;
    }
    if (strcmp(argv[0], "circle") == 0) {
        start_draw(shell, drawing, UCAD_DRAW_CIRCLE, argument);
        return;
    }
    if (strcmp(argv[0], "arc") == 0) {
        start_draw(shell, drawing, UCAD_DRAW_ARC, argument);
        return;
    }
    if (strcmp(argv[0], "line") == 0) {
        start_draw(shell, drawing, UCAD_DRAW_LINE, argument);
        return;
    }
    if (strcmp(argv[0], "rect") == 0 || strcmp(argv[0], "rectangle") == 0) {
        start_draw(shell, drawing, UCAD_DRAW_RECT, argument);
        return;
    }
    if (strcmp(argv[0], "text") == 0) {
        start_text_command(shell, drawing, argument, 0);
        return;
    }
    if (strcmp(argv[0], "snap") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            char which[32];
            snprintf(which, sizeof which, "%s", argv[1]);
            for (char *p = which; *p; p++) {
                *p = (char)tolower((unsigned char)*p);
            }
            if (strcmp(which, "on") == 0) {
                shell->grid_on = 1;
            } else if (strcmp(which, "off") == 0) {
                shell->grid_on = 0;
            } else {
                char *end = NULL;
                double spacing = strtod(which, &end);
                if (!end || end == which || *end || !(spacing > 0.0)) {
                    snprintf(shell->status, sizeof shell->status, "Snap spacing must be positive");
                    return;
                }
                shell->grid_spacing = spacing;
                shell->grid_on = 1;
            }
        }
        char value[32];
        format_snap(shell, value, sizeof value);
        snprintf(shell->status, sizeof shell->status, "Snap %s", value);
        return;
    }
    if (strcmp(argv[0], "osnap") == 0 || strcmp(argv[0], "os") == 0) {
        if (!apply_osnap_args(shell, argc, argv)) {
            return;
        }
        ucad_shell_show_osnap(shell);
        report_osnap(shell);
        return;
    }
    if (strcmp(argv[0], "new") == 0) {
        if (!new_has_room(shell, drawing)) {
            snprintf(shell->status, sizeof shell->status, "%s",
                     drawing || (shell->docs && shell->docs->count > 0) ? "Too many drawings" : "No drawing");
            return;
        }
        if (!argument[0]) {
            UcadDrawing *slot = take_new_slot(shell, drawing, view);
            if (!slot) {
                return;
            }
            label_untitled(slot);
            snprintf(shell->status, sizeof shell->status, "untitled");
            return;
        }
        char dest[512];
        if (!expand_user_path(argument, dest, sizeof dest) || !ensure_dxf_extension(dest, sizeof dest)) {
            snprintf(shell->status, sizeof shell->status, "Cannot create %s", argument);
            return;
        }
        if (path_readable(dest)) {
            snprintf(shell->status, sizeof shell->status, "Cannot create %s", dest);
            return;
        }
        UcadDrawing made;
        ucad_drawing_init(&made);
        char error[512];
        int unwritten = 0;
        if (!ucad_dxf_save(&made, dest, &unwritten, error, sizeof error)) {
            ucad_drawing_free(&made);
            snprintf(shell->status, sizeof shell->status, "Cannot create %s", dest);
            return;
        }
        remember_file(&made, dest);
        made.modified = 0;
        UcadDrawing *slot = take_new_slot(shell, drawing, view);
        if (!slot) {
            ucad_drawing_free(&made);
            return;
        }
        ucad_drawing_free(slot);
        *slot = made;
        memset(&made, 0, sizeof made);
        snprintf(shell->status, sizeof shell->status, "Created %s", slot->name);
        return;
    }
    if (strcmp(argv[0], "open") == 0) {
        UcadDrawing *shown = active_drawing(shell, drawing);
        if (!argument[0]) {
            if (!shown) {
                snprintf(shell->status, sizeof shell->status, "No drawing");
                return;
            }
            ucad_shell_show_file(shell, shown, 0);
            snprintf(shell->status, sizeof shell->status, "Open/Save");
            return;
        }
        load_drawing_file(shell, shown, view, tune, view_w, view_h, argument);
        return;
    }
    if (strcmp(argv[0], "save") == 0) {
        UcadDrawing *target = active_drawing(shell, drawing);
        if (!target) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        if (!argument[0]) {
            /* The card opens first so a replace question does not get cleared by filling the fields. */
            int named = target->path[0] != '\0';
            ucad_shell_show_file(shell, target, 1);
            if (!named) {
                snprintf(shell->status, sizeof shell->status, "Open/Save");
                return;
            }
            save_drawing(shell, target, target->path, target->dxf_binary ? 1 : 0, 1, NULL);
            return;
        }
        save_drawing(shell, target, argument, target->dxf_binary ? 1 : 0, 1, NULL);
        return;
    }
    int quit_force = 0;
    if (quit_command(argv[0], argument, &quit_force)) {
        UcadDrawing *target = drawing;
        if (shell->docs && shell->docs->count > 0 && shell->docs->active >= 0 &&
            shell->docs->active < shell->docs->count) {
            target = &shell->docs->items[shell->docs->active].drawing;
        }
        begin_quit(shell, target, quit_force);
        return;
    }
    if (strcmp(argv[0], "close") == 0) {
        int index = 0;
        if (shell->docs && shell->docs->count > 0) {
            index = shell->docs->active;
        }
        begin_close(shell, drawing, index);
        return;
    }
    if (strcmp(argv[0], "bd") == 0) {
        int index = 0;
        if (shell->docs && shell->docs->count > 0) {
            index = shell->docs->active;
        }
        if (argument[0]) {
            char *end = NULL;
            long tab = strtol(argument, &end, 10);
            if (end == argument || *end) {
                snprintf(shell->status, sizeof shell->status, "Tab index must be a number");
                return;
            }
            if (tab < 0 || tab > 1000000) {
                snprintf(shell->status, sizeof shell->status, "No tab %ld", tab);
                return;
            }
            index = (int)tab;
        }
        begin_close(shell, drawing, index);
        return;
    }
    if (strcmp(argv[0], "zoom") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            char which[32];
            snprintf(which, sizeof which, "%s", argv[1]);
            for (char *p = which; *p; p++) {
                *p = (char)tolower((unsigned char)*p);
            }
            if (strcmp(which, "e") == 0 || strcmp(which, "extents") == 0) {
                ucad_drawing_fit_view(view, tune, drawing, view_w, view_h);
            } else {
                double percent = strtod(argv[1], NULL);
                if (percent <= 0.0) {
                    snprintf(shell->status, sizeof shell->status, "Zoom percent must be positive");
                    return;
                }
                double ppu = (percent / 100.0) * UCAD_REFERENCE_LOGICAL_PX * (double)scale;
                ucad_view_set_ppu(view, ppu, tune);
            }
        }
        double basis = scale > 0.0f ? (double)scale : 1.0;
        double percent = 100.0 * exp(view->target_log_ppu) / (UCAD_REFERENCE_LOGICAL_PX * basis);
        snprintf(shell->status, sizeof shell->status, "Zoom %.4g%%", percent);
        return;
    }
    if (strcmp(argv[0], "ppu") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            ucad_view_set_ppu(view, strtod(argv[1], NULL), tune);
        }
        snprintf(shell->status, sizeof shell->status, "Pixels per unit %.6g", exp(view->target_log_ppu));
        return;
    }
    if (strcmp(argv[0], "pan") == 0 && (argc == 1 || argc == 3)) {
        if (argc == 3) {
            ucad_view_set_center(view, strtod(argv[1], NULL), strtod(argv[2], NULL));
        }
        snprintf(shell->status, sizeof shell->status, "Center %.6g, %.6g", view->target_center_x,
                 view->target_center_y);
        return;
    }
    if (strcmp(argv[0], "smooth") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            double seconds = strtod(argv[1], NULL);
            if (seconds < 0.0) {
                seconds = 0.0;
            }
            tune->smooth_tau_sec = seconds;
        }
        snprintf(shell->status, sizeof shell->status, "Smooth %.4g s", tune->smooth_tau_sec);
        return;
    }
    if (strcmp(argv[0], "sens") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            tune->zoom_per_pixel = strtod(argv[1], NULL);
        }
        snprintf(shell->status, sizeof shell->status, "Zoom per pixel %.6g", tune->zoom_per_pixel);
        return;
    }
    if (strcmp(argv[0], "zoomfactor") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            double factor = strtod(argv[1], NULL);
            if (!(factor >= UCAD_ZOOMFACTOR_MIN && factor <= UCAD_ZOOMFACTOR_MAX)) {
                snprintf(shell->status, sizeof shell->status, "Zoomfactor must be from %.4g to %.4g",
                         UCAD_ZOOMFACTOR_MIN, UCAD_ZOOMFACTOR_MAX);
                return;
            }
            tune->zoomfactor = factor;
        }
        snprintf(shell->status, sizeof shell->status, "Zoomfactor %.4g", tune->zoomfactor);
        return;
    }
    if (strcmp(argv[0], "gain") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            tune->pan_gain = strtod(argv[1], NULL);
        }
        snprintf(shell->status, sizeof shell->status, "Pan gain %.4g", tune->pan_gain);
        return;
    }
    if (strcmp(argv[0], "trackpad") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 2) {
            char mode[16];
            snprintf(mode, sizeof mode, "%s", argv[1]);
            for (char *p = mode; *p; p++) {
                *p = (char)tolower((unsigned char)*p);
            }
            if (strcmp(mode, "pan") == 0) {
                tune->precise_scroll_pans = 1;
            } else if (strcmp(mode, "zoom") == 0) {
                tune->precise_scroll_pans = 0;
            }
        }
        snprintf(shell->status, sizeof shell->status, "Trackpad scroll %s",
                 tune->precise_scroll_pans ? "pans" : "zooms");
        return;
    }
    snprintf(shell->status, sizeof shell->status, "Unknown command: %s", argv[0]);
}
