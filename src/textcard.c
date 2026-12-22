#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *k_just[] = {"Top left", "Top center", "Top right", "Middle left", "Middle",
                               "Middle right", "Left", "Center", "Right"};
static const double k_pi = 3.141592653589793;

static void copy_text(char *out, size_t out_n, const char *text)
{
    if (!out || out_n == 0) {
        return;
    }
    snprintf(out, out_n, "%s", text ? text : "");
}

static void just_align(int index, int *align_h, int *align_v)
{
    if (index < 0 || index > 8) {
        index = 6;
    }
    *align_h = index % 3;
    if (index < 3) {
        *align_v = 3;
    } else if (index < 6) {
        *align_v = 2;
    } else {
        *align_v = 0;
    }
}

static int just_index(int align_h, int align_v)
{
    if (align_h < 0) {
        align_h = 0;
    }
    if (align_h > 2) {
        align_h = 2;
    }
    if (align_v == 3) {
        return align_h;
    }
    if (align_v == 2) {
        return 3 + align_h;
    }
    return 6 + align_h;
}

static const char *style_name_at(const UcadDrawing *drawing, int style)
{
    if (!drawing || !drawing->styles || style < 0 || style >= drawing->style_count) {
        return "STANDARD";
    }
    if (!drawing->styles[style].name[0]) {
        return "STANDARD";
    }
    return drawing->styles[style].name;
}

static const char *style_name(const UcadDrawing *drawing)
{
    if (!drawing) {
        return "STANDARD";
    }
    return style_name_at(drawing, drawing->text_style);
}

static int selected_text(const UcadEntity *entity)
{
    return entity && entity->kind == UCAD_ENT_TEXT && entity->selected && !entity->block_owned;
}

static int same_number(double a, double b)
{
    double scale = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
    if (scale < 1.0) {
        scale = 1.0;
    }
    return fabs(a - b) <= 1.0e-9 * scale;
}

static int entity_style_fixed(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!drawing || !entity || !drawing->styles || entity->style < 0 || entity->style >= drawing->style_count) {
        return 0;
    }
    return drawing->styles[entity->style].height > 0.0;
}

static double entity_drawn_height(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity_style_fixed(drawing, entity)) {
        return drawing->styles[entity->style].height;
    }
    if (entity && entity->u0 > 0.0 && isfinite(entity->u0)) {
        return entity->u0;
    }
    return 1.0;
}

static double entity_shown_rotation(const UcadEntity *entity)
{
    int mtext = entity && (entity->flags & UCAD_TEXT_MTEXT) != 0;
    int fitted = entity && !mtext && (entity->align_h == 3 || entity->align_h == 5);
    if (fitted) {
        double dx = entity->x2 - entity->x;
        double dy = entity->y2 - entity->y;
        if (dx * dx + dy * dy > 1.0e-18) {
            return atan2(dy, dx) * (180.0 / k_pi);
        }
    }
    return entity ? entity->u1 : 0.0;
}

typedef struct TextSeen {
    int count;
    int style;
    int style_varies;
    double height;
    int height_varies;
    int variable_height;
    double rotation;
    int rotation_varies;
    int align_h;
    int align_v;
    int just_varies;
    int mtext_count;
    double width;
    int width_varies;
} TextSeen;

static int text_seen(const UcadDrawing *drawing, TextSeen *out)
{
    if (out) {
        memset(out, 0, sizeof *out);
    }
    if (!drawing || !out) {
        return 0;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!selected_text(entity)) {
            continue;
        }
        double height = entity_drawn_height(drawing, entity);
        double rotation = entity_shown_rotation(entity);
        int mtext = (entity->flags & UCAD_TEXT_MTEXT) != 0;
        if (out->count == 0) {
            out->style = entity->style;
            out->height = height;
            out->rotation = rotation;
            out->align_h = entity->align_h;
            out->align_v = entity->align_v;
        } else {
            if (strcmp(style_name_at(drawing, entity->style), style_name_at(drawing, out->style)) != 0) {
                out->style_varies = 1;
            }
            if (!same_number(height, out->height)) {
                out->height_varies = 1;
            }
            if (!same_number(rotation, out->rotation)) {
                out->rotation_varies = 1;
            }
            if (entity->align_h != out->align_h || entity->align_v != out->align_v) {
                out->just_varies = 1;
            }
        }
        if (!entity_style_fixed(drawing, entity)) {
            out->variable_height = 1;
        }
        if (mtext) {
            if (out->mtext_count == 0) {
                out->width = entity->u2;
            } else if (!same_number(entity->u2, out->width)) {
                out->width_varies = 1;
            }
            out->mtext_count++;
        }
        out->count++;
    }
    return out->count;
}

static void copy_varies(char *out, size_t out_n)
{
    copy_text(out, out_n, "*VARIES*");
}

void ucad_text_reset(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    drawing->text_style = -1;
    drawing->text_height = 1.0;
    drawing->text_rotation = 0.0;
    drawing->text_align_h = 0;
    drawing->text_align_v = 0;
    drawing->text_width = 0.0;
}

int ucad_text_set_style(UcadDrawing *drawing, int index)
{
    if (!drawing) {
        return 0;
    }
    if (drawing->style_count <= 0) {
        if (index != 0 && index != -1) {
            return 0;
        }
        drawing->text_style = -1;
        return 1;
    }
    if (index < 0 || index >= drawing->style_count) {
        return 0;
    }
    drawing->text_style = index;
    return 1;
}

int ucad_text_set_height(UcadDrawing *drawing, double height)
{
    if (!drawing || !isfinite(height) || !(height > 0.0)) {
        return 0;
    }
    drawing->text_height = height;
    return 1;
}

int ucad_text_set_rotation(UcadDrawing *drawing, double degrees)
{
    if (!drawing || !isfinite(degrees)) {
        return 0;
    }
    drawing->text_rotation = degrees;
    return 1;
}

int ucad_text_set_width(UcadDrawing *drawing, double width)
{
    if (!drawing || !isfinite(width) || width < 0.0) {
        return 0;
    }
    drawing->text_width = width;
    return 1;
}

int ucad_text_set_just(UcadDrawing *drawing, int align_h, int align_v)
{
    if (!drawing || align_h < 0 || align_h > 2) {
        return 0;
    }
    if (align_v != 0 && align_v != 2 && align_v != 3) {
        return 0;
    }
    drawing->text_align_h = align_h;
    drawing->text_align_v = align_v;
    return 1;
}

int ucad_text_height_fixed(const UcadDrawing *drawing)
{
    TextSeen seen;
    if (text_seen(drawing, &seen)) {
        return seen.variable_height ? 0 : 1;
    }
    if (!drawing || !drawing->styles || drawing->text_style < 0 || drawing->text_style >= drawing->style_count) {
        return 0;
    }
    return drawing->styles[drawing->text_style].height > 0.0;
}

double ucad_text_place_height(const UcadDrawing *drawing)
{
    if (ucad_text_height_fixed(drawing)) {
        return drawing->styles[drawing->text_style].height;
    }
    if (drawing && isfinite(drawing->text_height) && drawing->text_height > 0.0) {
        return drawing->text_height;
    }
    return 1.0;
}

int ucad_text_row_count(int open_mask)
{
    int count = 3;
    if (open_mask & UCAD_TEXT_OPEN_APPEAR) {
        count += 4;
    }
    if (open_mask & UCAD_TEXT_OPEN_MULTI) {
        count += 1;
    }
    return count;
}

int ucad_text_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_TEXT_APPEAR;
    }
    if (open_mask & UCAD_TEXT_OPEN_APPEAR) {
        if (row == at++) {
            return UCAD_TEXT_STYLE;
        }
        if (row == at++) {
            return UCAD_TEXT_HEIGHT;
        }
        if (row == at++) {
            return UCAD_TEXT_ROT;
        }
        if (row == at++) {
            return UCAD_TEXT_JUST;
        }
    }
    if (row == at++) {
        return UCAD_TEXT_MULTI;
    }
    if (open_mask & UCAD_TEXT_OPEN_MULTI) {
        if (row == at++) {
            return UCAD_TEXT_WIDTH;
        }
    }
    return 0;
}

const char *ucad_text_row_label(int kind)
{
    switch (kind) {
    case UCAD_TEXT_APPEAR:
        return "Appearance";
    case UCAD_TEXT_STYLE:
        return "Style";
    case UCAD_TEXT_HEIGHT:
        return "Height";
    case UCAD_TEXT_ROT:
        return "Rotation";
    case UCAD_TEXT_JUST:
        return "Justification";
    case UCAD_TEXT_MULTI:
        return "Multiline";
    case UCAD_TEXT_WIDTH:
        return "Width";
    default:
        return "";
    }
}

void ucad_text_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!drawing) {
        return;
    }
    TextSeen seen;
    int selected = text_seen(drawing, &seen);
    if (kind == UCAD_TEXT_STYLE) {
        if (selected && seen.style_varies) {
            copy_varies(out, out_n);
            return;
        }
        copy_text(out, out_n, selected ? style_name_at(drawing, seen.style) : style_name(drawing));
        return;
    }
    if (kind == UCAD_TEXT_HEIGHT) {
        if (selected && seen.height_varies) {
            copy_varies(out, out_n);
            return;
        }
        snprintf(out, out_n, "%.6g", selected ? seen.height : ucad_text_place_height(drawing));
        return;
    }
    if (kind == UCAD_TEXT_ROT) {
        if (selected && seen.rotation_varies) {
            copy_varies(out, out_n);
            return;
        }
        snprintf(out, out_n, "%.6g", selected ? seen.rotation : drawing->text_rotation);
        return;
    }
    if (kind == UCAD_TEXT_JUST) {
        if (selected) {
            if (seen.just_varies) {
                copy_varies(out, out_n);
                return;
            }
            if (seen.align_h == 3) {
                copy_text(out, out_n, "Align");
                return;
            }
            if (seen.align_h == 5) {
                copy_text(out, out_n, "Fit");
                return;
            }
            copy_text(out, out_n, k_just[just_index(seen.align_h, seen.align_v)]);
            return;
        }
        copy_text(out, out_n, k_just[just_index(drawing->text_align_h, drawing->text_align_v)]);
        return;
    }
    if (kind == UCAD_TEXT_WIDTH) {
        if (selected && seen.mtext_count > 0) {
            if (seen.width_varies) {
                copy_varies(out, out_n);
                return;
            }
            snprintf(out, out_n, "%.6g", seen.width);
            return;
        }
        snprintf(out, out_n, "%.6g", drawing->text_width);
    }
}

int ucad_text_menu_for(int kind)
{
    if (kind == UCAD_TEXT_STYLE) {
        return UCAD_TEXT_MENU_STYLE;
    }
    if (kind == UCAD_TEXT_JUST) {
        return UCAD_TEXT_MENU_JUST;
    }
    return 0;
}

int ucad_text_choice_count(const UcadDrawing *drawing, int menu)
{
    if (menu == UCAD_TEXT_MENU_STYLE) {
        if (drawing && drawing->style_count > 0) {
            return drawing->style_count;
        }
        return 1;
    }
    if (menu == UCAD_TEXT_MENU_JUST) {
        return 9;
    }
    return 0;
}

void ucad_text_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n)
{
    if (menu == UCAD_TEXT_MENU_STYLE) {
        if (!drawing || drawing->style_count <= 0) {
            copy_text(out, out_n, choice == 0 ? "STANDARD" : "");
            return;
        }
        if (choice >= 0 && choice < drawing->style_count && drawing->styles) {
            const char *name = drawing->styles[choice].name;
            copy_text(out, out_n, name[0] ? name : "STANDARD");
            return;
        }
    } else if (menu == UCAD_TEXT_MENU_JUST) {
        if (choice >= 0 && choice < 9) {
            copy_text(out, out_n, k_just[choice]);
            return;
        }
    }
    copy_text(out, out_n, "");
}

int ucad_text_choice_selected(const UcadDrawing *drawing, int menu)
{
    if (!drawing) {
        return 0;
    }
    TextSeen seen;
    int selected = text_seen(drawing, &seen);
    if (menu == UCAD_TEXT_MENU_STYLE) {
        if (selected) {
            if (seen.style_varies || drawing->style_count <= 0) {
                return seen.style_varies ? -1 : 0;
            }
            if (seen.style < 0 || seen.style >= drawing->style_count) {
                return -1;
            }
            return seen.style;
        }
        if (drawing->style_count <= 0 || drawing->text_style < 0 || drawing->text_style >= drawing->style_count) {
            return 0;
        }
        return drawing->text_style;
    }
    if (menu == UCAD_TEXT_MENU_JUST) {
        if (selected) {
            if (seen.just_varies || seen.align_h < 0 || seen.align_h > 2) {
                return -1;
            }
            if (seen.align_v != 0 && seen.align_v != 2 && seen.align_v != 3) {
                return -1;
            }
            return just_index(seen.align_h, seen.align_v);
        }
        return just_index(drawing->text_align_h, drawing->text_align_v);
    }
    return 0;
}

static int apply_style_selection(UcadDrawing *drawing, int choice)
{
    int style = choice;
    if (drawing->style_count <= 0) {
        if (choice != 0 && choice != -1) {
            return 0;
        }
        style = -1;
    } else if (choice < 0 || choice >= drawing->style_count) {
        return 0;
    }
    double fixed_height = 0.0;
    int fixed = style >= 0 && drawing->styles && drawing->styles[style].height > 0.0;
    if (fixed) {
        fixed_height = drawing->styles[style].height;
    }
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_text(entity)) {
            continue;
        }
        if (entity->style != style) {
            entity->style = style;
            changed = 1;
        }
        if (fixed && !same_number(entity->u0, fixed_height)) {
            entity->u0 = fixed_height;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

static int apply_just_selection(UcadDrawing *drawing, int choice)
{
    if (choice < 0 || choice > 8) {
        return 0;
    }
    int align_h = 0;
    int align_v = 0;
    just_align(choice, &align_h, &align_v);
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_text(entity)) {
            continue;
        }
        if (entity->align_h != align_h || entity->align_v != align_v) {
            entity->align_h = align_h;
            entity->align_v = align_v;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

int ucad_text_apply_choice(UcadDrawing *drawing, int menu, int choice)
{
    if (!drawing) {
        return 0;
    }
    TextSeen seen;
    int selected = text_seen(drawing, &seen);
    if (menu == UCAD_TEXT_MENU_STYLE) {
        if (selected) {
            return apply_style_selection(drawing, choice);
        }
        return ucad_text_set_style(drawing, choice);
    }
    if (menu == UCAD_TEXT_MENU_JUST) {
        if (choice < 0 || choice > 8) {
            return 0;
        }
        if (selected) {
            return apply_just_selection(drawing, choice);
        }
        int align_h = 0;
        int align_v = 0;
        just_align(choice, &align_h, &align_v);
        return ucad_text_set_just(drawing, align_h, align_v);
    }
    return 0;
}

void ucad_text_prompt(const UcadShell *shell, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (!shell) {
        snprintf(out, out_n, "Ready");
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_START) {
        if (shell->text_fit == 3 || shell->text_fit == 5) {
            snprintf(out, out_n, "Specify first endpoint of text baseline:");
        } else {
            snprintf(out, out_n, "Specify start point of text or [Justify/Align/Fit]:");
        }
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_SECOND) {
        snprintf(out, out_n, "Specify second endpoint of text baseline:");
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_LINE || shell->text_phase == UCAD_TEXT_PHASE_BODY) {
        snprintf(out, out_n, "Enter text:");
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_INSERT) {
        snprintf(out, out_n, "Specify insertion point:");
        return;
    }
    if (shell->text_phase == UCAD_TEXT_PHASE_JUST) {
        snprintf(out, out_n, "Enter justification [Left/Center/Right/TL/TC/TR/ML/MC/MR/BL/BC/BR]:");
        return;
    }
    snprintf(out, out_n, "Ready");
}

void ucad_text_boxes(float scale, float card_x, UcadUnitsBoxes *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    float value_scale = text_scale - scale / 6.0f;
    if (value_scale < 0.5f) {
        value_scale = 0.5f;
    }
    float text_h = 8.0f * text_scale;
    float value_h = 8.0f * value_scale;
    float pad = 8.0f * scale;
    float widest = ucad_text_width("-359.9", value_scale);
    float standard = ucad_text_width("STANDARD", value_scale);
    if (standard > widest) {
        widest = standard;
    }
    for (int i = 0; i < 9; i++) {
        float text_w = ucad_text_width(k_just[i], value_scale);
        if (text_w > widest) {
            widest = text_w;
        }
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    UcadUnitsBoxes hatch;
    UcadUnitsBoxes units;
    ucad_hatch_boxes(scale, card_x, &hatch);
    ucad_units_boxes(scale, card_x, &units);
    if (hatch.box_w > box_w) {
        box_w = hatch.box_w;
    }
    if (units.box_w > box_w) {
        box_w = units.box_w;
    }
    static const char *row_labels[] = {"Style: ", "Height: ", "Rotation: ", "Justification: ", "Width: "};
    float label_w = 0.0f;
    for (int i = 0; i < 5; i++) {
        float text_w = ucad_text_width(row_labels[i], text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Text", text_scale);
    float section = card_x + pad + text_h + ucad_text_width("Appearance", text_scale);
    float multi = card_x + pad + text_h + ucad_text_width("Multiline", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    if (section + pad > right) {
        right = section + pad;
    }
    if (multi + pad > right) {
        right = multi + pad;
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

static int text_edit_section(int kind)
{
    if (kind == UCAD_TEXT_HEIGHT || kind == UCAD_TEXT_ROT) {
        return UCAD_TEXT_OPEN_APPEAR;
    }
    if (kind == UCAD_TEXT_WIDTH) {
        return UCAD_TEXT_OPEN_MULTI;
    }
    return 0;
}

static int text_menu_section(int menu)
{
    if (menu == UCAD_TEXT_MENU_STYLE || menu == UCAD_TEXT_MENU_JUST) {
        return UCAD_TEXT_OPEN_APPEAR;
    }
    return 0;
}

static void resume_text_command(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    if (shell->text_phase == 0) {
        snprintf(shell->status, sizeof shell->status, "Ready");
        return;
    }
    shell->command_open = 1;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    ucad_text_prompt(shell, shell->status, sizeof shell->status);
}

static void text_insert(UcadShell *shell, char ch)
{
    if (shell->text_len >= (int)sizeof shell->text_text - 1) {
        return;
    }
    int caret = shell->text_caret;
    if (caret < 0 || caret > shell->text_len) {
        caret = shell->text_len;
    }
    memmove(shell->text_text + caret + 1, shell->text_text + caret, (size_t)(shell->text_len - caret + 1));
    shell->text_text[caret] = ch;
    shell->text_len++;
    shell->text_caret = caret + 1;
}

static void begin_text_edit(UcadShell *shell, const UcadDrawing *drawing, int kind)
{
    char text[32];
    ucad_text_value_text(drawing, kind, text, sizeof text);
    char *end = NULL;
    double number = text[0] ? strtod(text, &end) : 0.0;
    if (!text[0] || !end || *end != 0 || !isfinite(number)) {
        text[0] = 0;
    }
    snprintf(shell->text_text, sizeof shell->text_text, "%s", text);
    shell->text_len = (int)strlen(shell->text_text);
    shell->text_caret = shell->text_len;
    shell->text_edit = kind;
    shell->text_menu = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static void write_rotation(UcadEntity *entity, double degrees, int *changed)
{
    int mtext = (entity->flags & UCAD_TEXT_MTEXT) != 0;
    int fitted = !mtext && (entity->align_h == 3 || entity->align_h == 5);
    if (fitted) {
        double dx = entity->x2 - entity->x;
        double dy = entity->y2 - entity->y;
        double span = hypot(dx, dy);
        if (span > 1.0e-9 && isfinite(span)) {
            double rad = degrees * (k_pi / 180.0);
            double nx = entity->x + cos(rad) * span;
            double ny = entity->y + sin(rad) * span;
            if (!same_number(entity->x2, nx) || !same_number(entity->y2, ny)) {
                entity->x2 = nx;
                entity->y2 = ny;
                *changed = 1;
            }
        }
    }
    if (!same_number(entity->u1, degrees)) {
        entity->u1 = degrees;
        *changed = 1;
    }
}

static int commit_text_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->text_edit) {
        return 1;
    }
    int kind = shell->text_edit;
    char *end = NULL;
    double number = shell->text_text[0] ? strtod(shell->text_text, &end) : 0.0;
    int parsed = shell->text_text[0] && end && *end == 0 && isfinite(number);
    TextSeen seen;
    int selected = text_seen(drawing, &seen);
    int ok = 0;
    if (!parsed) {
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    } else if (kind == UCAD_TEXT_HEIGHT) {
        if (!(number > 0.0)) {
            snprintf(shell->status, sizeof shell->status, "Height must be positive");
        } else if (selected && !seen.variable_height) {
            snprintf(shell->status, sizeof shell->status, "Style height is fixed");
        } else if (selected) {
            int changed = 0;
            for (int i = 0; i < drawing->ent_count; i++) {
                UcadEntity *entity = &drawing->entities[i];
                if (!selected_text(entity) || entity_style_fixed(drawing, entity)) {
                    continue;
                }
                if (!same_number(entity->u0, number)) {
                    entity->u0 = number;
                    changed = 1;
                }
            }
            if (changed) {
                drawing->modified = 1;
            }
            ok = 1;
        } else {
            ok = ucad_text_set_height(drawing, number);
            if (!ok) {
                snprintf(shell->status, sizeof shell->status, "Height must be positive");
            }
        }
    } else if (kind == UCAD_TEXT_ROT) {
        if (selected) {
            int changed = 0;
            for (int i = 0; i < drawing->ent_count; i++) {
                UcadEntity *entity = &drawing->entities[i];
                if (!selected_text(entity)) {
                    continue;
                }
                write_rotation(entity, number, &changed);
            }
            if (changed) {
                drawing->modified = 1;
            }
            ok = 1;
        } else {
            ok = ucad_text_set_rotation(drawing, number);
            if (!ok) {
                snprintf(shell->status, sizeof shell->status, "Rotation must be a number");
            }
        }
    } else if (kind == UCAD_TEXT_WIDTH) {
        if (number < 0.0) {
            snprintf(shell->status, sizeof shell->status, "Width must be 0 or greater");
        } else if (selected && seen.mtext_count > 0) {
            int changed = 0;
            for (int i = 0; i < drawing->ent_count; i++) {
                UcadEntity *entity = &drawing->entities[i];
                if (!selected_text(entity) || (entity->flags & UCAD_TEXT_MTEXT) == 0) {
                    continue;
                }
                if (!same_number(entity->u2, number)) {
                    entity->u2 = number;
                    changed = 1;
                }
            }
            if (changed) {
                drawing->modified = 1;
            }
            ok = 1;
        } else {
            ok = ucad_text_set_width(drawing, number);
            if (!ok) {
                snprintf(shell->status, sizeof shell->status, "Width must be 0 or greater");
            }
        }
    } else {
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    }
    if (ok) {
        shell->text_edit = 0;
        resume_text_command(shell);
    }
    return ok;
}

static void open_text_menu(UcadShell *shell, const UcadDrawing *drawing, int menu)
{
    shell->text_edit = 0;
    shell->units_menu = 0;
    shell->hatch_menu = 0;
    shell->line_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    if (shell->text_menu == menu) {
        shell->text_menu = 0;
        return;
    }
    shell->text_menu = menu;
    int selected = ucad_text_choice_selected(drawing, menu);
    int count = ucad_text_choice_count(drawing, menu);
    shell->text_scroll = selected;
    if (shell->text_scroll > count - 1) {
        shell->text_scroll = count - 1;
    }
    if (shell->text_scroll < 0) {
        shell->text_scroll = 0;
    }
}

void ucad_text_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy)
{
    if (!shell || !shell->text_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->text_scroll--;
    } else {
        shell->text_scroll++;
    }
    int count = ucad_text_choice_count(drawing, shell->text_menu);
    if (shell->text_scroll > count - 1) {
        shell->text_scroll = count - 1;
    }
    if (shell->text_scroll < 0) {
        shell->text_scroll = 0;
    }
}

void ucad_text_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_TEXT_CHOICE) {
        int menu = shell->text_menu;
        if (ucad_text_apply_choice(drawing, menu, hit->value)) {
            shell->text_menu = 0;
        }
        return;
    }
    if (hit->part == UCAD_TEXT_DISMISS) {
        shell->text_menu = 0;
        shell->text_edit = 0;
        return;
    }
    if (shell->text_edit && hit->part != shell->text_edit) {
        if (!commit_text_edit(shell, drawing)) {
            shell->text_edit = 0;
        }
    }
    int bit = 0;
    if (hit->part == UCAD_TEXT_APPEAR) {
        bit = UCAD_TEXT_OPEN_APPEAR;
    } else if (hit->part == UCAD_TEXT_MULTI) {
        bit = UCAD_TEXT_OPEN_MULTI;
    }
    if (bit) {
        shell->text_open ^= bit;
        if (!(shell->text_open & bit) && text_menu_section(shell->text_menu) == bit) {
            shell->text_menu = 0;
        }
        if (!(shell->text_open & bit) && text_edit_section(shell->text_edit) == bit) {
            shell->text_edit = 0;
        }
        return;
    }
    if (hit->part == UCAD_TEXT_HEIGHT && ucad_text_height_fixed(drawing)) {
        snprintf(shell->status, sizeof shell->status, "Style height is fixed");
        return;
    }
    if (hit->part == UCAD_TEXT_HEIGHT || hit->part == UCAD_TEXT_ROT || hit->part == UCAD_TEXT_WIDTH) {
        begin_text_edit(shell, drawing, hit->part);
        return;
    }
    int menu = ucad_text_menu_for(hit->part);
    if (menu) {
        open_text_menu(shell, drawing, menu);
        return;
    }
    shell->text_menu = 0;
}

int ucad_text_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->text_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->text_menu) {
            shell->text_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    int kind = shell->text_edit;
    if (is_text) {
        int digit = text >= '0' && text <= '9';
        int dot = text == '.';
        int minus = text == '-' && kind == UCAD_TEXT_ROT && shell->text_caret == 0;
        if (!digit && !dot && !minus) {
            return 1;
        }
        if (dot) {
            for (int i = 0; i < shell->text_len; i++) {
                if (shell->text_text[i] == '.') {
                    return 1;
                }
            }
        }
        if (minus) {
            for (int i = 0; i < shell->text_len; i++) {
                if (shell->text_text[i] == '-') {
                    return 1;
                }
            }
        }
        text_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->text_edit = 0;
        resume_text_command(shell);
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_text_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->text_caret > 0) {
            int caret = shell->text_caret;
            memmove(shell->text_text + caret - 1, shell->text_text + caret,
                    (size_t)(shell->text_len - caret + 1));
            shell->text_caret = caret - 1;
            shell->text_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_DELETE) {
        if (shell->text_caret >= 0 && shell->text_caret < shell->text_len) {
            memmove(shell->text_text + shell->text_caret, shell->text_text + shell->text_caret + 1,
                    (size_t)(shell->text_len - shell->text_caret));
            shell->text_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->text_caret > 0) {
        shell->text_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->text_caret < shell->text_len) {
        shell->text_caret++;
        return 1;
    }
    return 1;
}

void ucad_text_reveal_selection(UcadShell *shell, const UcadDrawing *drawing)
{
    if (!shell || !drawing) {
        return;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        if (selected_text(&drawing->entities[i])) {
            ucad_shell_show_text(shell);
            return;
        }
    }
}
