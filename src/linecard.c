#include "ucad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double k_dashed[] = {0.5, -0.25};
static const double k_dotted[] = {0.0, -0.25};
static const double k_hidden[] = {0.25, -0.125};
static const double k_center[] = {1.25, -0.25, 0.25, -0.25};
static const double k_phantom[] = {1.25, -0.25, 0.25, -0.25, 0.25, -0.25};

static void copy_text(char *out, size_t out_n, const char *text)
{
    if (!out || out_n == 0) {
        return;
    }
    snprintf(out, out_n, "%s", text ? text : "");
}

static int same_word(const char *token, const char *word)
{
    if (!token || !word) {
        return 0;
    }
    while (*word) {
        if (tolower((unsigned char)*token) != tolower((unsigned char)*word)) {
            return 0;
        }
        token++;
        word++;
    }
    return *token == 0;
}

static int same_number(double a, double b)
{
    double scale = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
    if (scale < 1.0) {
        scale = 1.0;
    }
    return fabs(a - b) <= 1.0e-9 * scale;
}

static int stroke_kind(int kind)
{
    return kind == UCAD_ENT_LINE || kind == UCAD_ENT_POLY || kind == UCAD_ENT_CIRCLE || kind == UCAD_ENT_ARC ||
           kind == UCAD_ENT_ELLIPSE || kind == UCAD_ENT_SPLINE || kind == UCAD_ENT_XLINE || kind == UCAD_ENT_RAY ||
           kind == UCAD_ENT_DIM;
}

static int selected_stroke(const UcadEntity *entity)
{
    return entity && entity->selected && !entity->block_owned && stroke_kind(entity->kind);
}

typedef struct LineSeen {
    int count;
    int color;
    int truecolor;
    int color_varies;
    int ltype;
    int ltype_varies;
    int weight;
    int weight_varies;
    double ltscale;
    int scale_varies;
} LineSeen;

static int line_seen(const UcadDrawing *drawing, LineSeen *out)
{
    if (out) {
        memset(out, 0, sizeof *out);
        out->color = 256;
        out->truecolor = -1;
        out->ltype = -1;
        out->weight = -1;
        out->ltscale = 1.0;
    }
    if (!drawing || !drawing->entities || !out) {
        return 0;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!selected_stroke(entity)) {
            continue;
        }
        if (out->count == 0) {
            out->color = entity->color;
            out->truecolor = entity->truecolor;
            out->ltype = entity->ltype;
            out->weight = entity->weight;
            out->ltscale = entity->ltscale;
        } else {
            int true_a = out->truecolor >= 0;
            int true_b = entity->truecolor >= 0;
            if (true_a != true_b || (true_a && out->truecolor != entity->truecolor) ||
                (!true_a && out->color != entity->color)) {
                out->color_varies = 1;
            }
            if (out->ltype != entity->ltype) {
                out->ltype_varies = 1;
            }
            if (out->weight != entity->weight) {
                out->weight_varies = 1;
            }
            if (!same_number(out->ltscale, entity->ltscale)) {
                out->scale_varies = 1;
            }
        }
        out->count++;
    }
    return out->count > 0;
}

static void copy_varies(char *out, size_t out_n)
{
    copy_text(out, out_n, "*VARIES*");
}

static int weight_known(int hundredths)
{
    if (hundredths == -1 || hundredths == -2 || hundredths == -3) {
        return 1;
    }
    int count = ucad_lineweight_standard_count();
    for (int i = 0; i < count; i++) {
        if (ucad_lineweight_standard_at(i) == hundredths) {
            return 1;
        }
    }
    return 0;
}

/* Slots 0..4 are the patterns the linetype menu always offers. */
static int standard_slot(const char *name)
{
    if (same_word(name, "DASHED") || same_word(name, "DASH")) {
        return 0;
    }
    if (same_word(name, "DOT") || same_word(name, "DOTTED")) {
        return 1;
    }
    if (same_word(name, "HIDDEN")) {
        return 2;
    }
    if (same_word(name, "CENTER")) {
        return 3;
    }
    if (same_word(name, "PHANTOM")) {
        return 4;
    }
    return -1;
}

static int ltype_is_custom(const char *name)
{
    if (!name || !name[0]) {
        return 0;
    }
    if (same_word(name, "BYLAYER") || same_word(name, "BYBLOCK") || same_word(name, "CONTINUOUS") ||
        same_word(name, "SOLID") || same_word(name, "CONT")) {
        return 0;
    }
    return standard_slot(name) < 0;
}

static int custom_ltype_count(const UcadDrawing *drawing)
{
    int count = 0;
    if (!drawing || !drawing->ltypes) {
        return 0;
    }
    for (int i = 0; i < drawing->ltype_count; i++) {
        if (ltype_is_custom(drawing->ltypes[i].name)) {
            count++;
        }
    }
    return count;
}

static int custom_ltype_index(const UcadDrawing *drawing, int nth, int *ltype)
{
    if (!drawing || !drawing->ltypes || nth < 0) {
        return 0;
    }
    int seen = 0;
    for (int i = 0; i < drawing->ltype_count; i++) {
        if (!ltype_is_custom(drawing->ltypes[i].name)) {
            continue;
        }
        if (seen == nth) {
            *ltype = i;
            return 1;
        }
        seen++;
    }
    return 0;
}

static int named_ltype_choice(const char *name)
{
    if (same_word(name, "BYLAYER")) {
        return 0;
    }
    if (same_word(name, "BYBLOCK")) {
        return 1;
    }
    if (same_word(name, "CONTINUOUS") || same_word(name, "SOLID") || same_word(name, "CONT")) {
        return 2;
    }
    int slot = standard_slot(name);
    if (slot >= 0) {
        return 3 + slot;
    }
    return -1;
}

static void pretty_ltype_name(const char *raw, char *out, size_t out_n)
{
    if (!raw || !raw[0]) {
        copy_text(out, out_n, "");
        return;
    }
    if (same_word(raw, "CONTINUOUS") || same_word(raw, "SOLID") || same_word(raw, "CONT")) {
        copy_text(out, out_n, "Continuous");
        return;
    }
    if (same_word(raw, "DASHED") || same_word(raw, "DASH")) {
        copy_text(out, out_n, "Dashed");
        return;
    }
    if (same_word(raw, "DOT") || same_word(raw, "DOTTED")) {
        copy_text(out, out_n, "Dotted");
        return;
    }
    if (same_word(raw, "HIDDEN")) {
        copy_text(out, out_n, "Hidden");
        return;
    }
    if (same_word(raw, "CENTER")) {
        copy_text(out, out_n, "Center");
        return;
    }
    if (same_word(raw, "PHANTOM")) {
        copy_text(out, out_n, "Phantom");
        return;
    }
    copy_text(out, out_n, raw);
}

static void ltype_display(const UcadDrawing *drawing, int ltype, char *out, size_t out_n)
{
    if (ltype == -1) {
        copy_text(out, out_n, "ByLayer");
        return;
    }
    if (ltype == -2) {
        copy_text(out, out_n, "ByBlock");
        return;
    }
    if (ltype == -3) {
        copy_text(out, out_n, "Continuous");
        return;
    }
    if (drawing && drawing->ltypes && ltype >= 0 && ltype < drawing->ltype_count) {
        pretty_ltype_name(drawing->ltypes[ltype].name, out, out_n);
        return;
    }
    copy_text(out, out_n, "ByLayer");
}

static void color_display(int color, int truecolor, char *out, size_t out_n)
{
    if (truecolor >= 0) {
        snprintf(out, out_n, "#%06X", truecolor & 0xFFFFFF);
        return;
    }
    if (color == 256) {
        copy_text(out, out_n, "ByLayer");
        return;
    }
    if (color == 0) {
        copy_text(out, out_n, "ByBlock");
        return;
    }
    if (color >= 1 && color <= 255) {
        snprintf(out, out_n, "%d", color);
        return;
    }
    copy_text(out, out_n, "ByLayer");
}

static void weight_display(int weight, char *out, size_t out_n)
{
    if (weight == -1) {
        copy_text(out, out_n, "ByLayer");
        return;
    }
    if (weight == -2) {
        copy_text(out, out_n, "ByBlock");
        return;
    }
    if (weight == -3) {
        copy_text(out, out_n, "Default");
        return;
    }
    ucad_lineweight_text(weight, out, out_n);
}

void ucad_line_reset(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    drawing->line_color = 256;
    drawing->line_ltype = -1;
    drawing->line_weight = -1;
    drawing->line_ltscale = 1.0;
}

int ucad_line_set_color(UcadDrawing *drawing, int color)
{
    if (!drawing) {
        return 0;
    }
    if (color != 0 && color != 256 && (color < 1 || color > 255)) {
        return 0;
    }
    drawing->line_color = color;
    return 1;
}

int ucad_line_set_ltype(UcadDrawing *drawing, int ltype)
{
    if (!drawing) {
        return 0;
    }
    if (ltype < -3) {
        return 0;
    }
    if (ltype >= 0 && (!drawing->ltypes || ltype >= drawing->ltype_count)) {
        return 0;
    }
    drawing->line_ltype = ltype;
    return 1;
}

int ucad_line_set_weight(UcadDrawing *drawing, int hundredths)
{
    if (!drawing || !weight_known(hundredths)) {
        return 0;
    }
    drawing->line_weight = hundredths;
    return 1;
}

int ucad_line_set_ltscale(UcadDrawing *drawing, double scale)
{
    if (!drawing || !isfinite(scale) || !(scale > 0.0)) {
        return 0;
    }
    drawing->line_ltscale = scale;
    return 1;
}

int ucad_line_row_count(int open_mask)
{
    int count = 3;
    if (open_mask & UCAD_LINE_OPEN_APPEAR) {
        count += 3;
    }
    if (open_mask & UCAD_LINE_OPEN_SCALE) {
        count += 1;
    }
    return count;
}

int ucad_line_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_LINE_APPEAR;
    }
    if (open_mask & UCAD_LINE_OPEN_APPEAR) {
        if (row == at++) {
            return UCAD_LINE_COLOR;
        }
        if (row == at++) {
            return UCAD_LINE_LTYPE;
        }
        if (row == at++) {
            return UCAD_LINE_WEIGHT;
        }
    }
    if (row == at++) {
        return UCAD_LINE_SCALE;
    }
    if (open_mask & UCAD_LINE_OPEN_SCALE) {
        if (row == at++) {
            return UCAD_LINE_LTSCALE;
        }
    }
    return 0;
}

const char *ucad_line_row_label(int kind)
{
    switch (kind) {
    case UCAD_LINE_APPEAR:
        return "Appearance";
    case UCAD_LINE_COLOR:
        return "Color";
    case UCAD_LINE_LTYPE:
        return "Linetype";
    case UCAD_LINE_WEIGHT:
        return "Lineweight";
    case UCAD_LINE_SCALE:
        return "Scale";
    case UCAD_LINE_LTSCALE:
        return "Linetype scale";
    default:
        return "";
    }
}

void ucad_line_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!drawing) {
        return;
    }
    LineSeen seen;
    int selected = line_seen(drawing, &seen);
    if (kind == UCAD_LINE_COLOR) {
        if (selected && seen.color_varies) {
            copy_varies(out, out_n);
            return;
        }
        color_display(selected ? seen.color : drawing->line_color, selected ? seen.truecolor : -1, out, out_n);
        return;
    }
    if (kind == UCAD_LINE_LTYPE) {
        if (selected && seen.ltype_varies) {
            copy_varies(out, out_n);
            return;
        }
        ltype_display(drawing, selected ? seen.ltype : drawing->line_ltype, out, out_n);
        return;
    }
    if (kind == UCAD_LINE_WEIGHT) {
        if (selected && seen.weight_varies) {
            copy_varies(out, out_n);
            return;
        }
        weight_display(selected ? seen.weight : drawing->line_weight, out, out_n);
        return;
    }
    if (kind == UCAD_LINE_LTSCALE) {
        if (selected && seen.scale_varies) {
            copy_varies(out, out_n);
            return;
        }
        snprintf(out, out_n, "%.6g", selected ? seen.ltscale : drawing->line_ltscale);
    }
}

int ucad_line_menu_for(int kind)
{
    if (kind == UCAD_LINE_COLOR) {
        return UCAD_LINE_MENU_COLOR;
    }
    if (kind == UCAD_LINE_LTYPE) {
        return UCAD_LINE_MENU_LTYPE;
    }
    if (kind == UCAD_LINE_WEIGHT) {
        return UCAD_LINE_MENU_WEIGHT;
    }
    return 0;
}

int ucad_line_choice_count(const UcadDrawing *drawing, int menu)
{
    if (menu == UCAD_LINE_MENU_COLOR) {
        return 257;
    }
    if (menu == UCAD_LINE_MENU_LTYPE) {
        return 8 + custom_ltype_count(drawing);
    }
    if (menu == UCAD_LINE_MENU_WEIGHT) {
        return 3 + ucad_lineweight_standard_count();
    }
    return 0;
}

static int color_from_choice(int choice, int *color)
{
    if (choice == 0) {
        *color = 256;
        return 1;
    }
    if (choice == 1) {
        *color = 0;
        return 1;
    }
    if (choice >= 2 && choice <= 256) {
        *color = choice - 1;
        return 1;
    }
    return 0;
}

static int ltype_from_choice(UcadDrawing *drawing, int choice, int *ltype)
{
    if (choice == 0) {
        *ltype = -1;
        return 1;
    }
    if (choice == 1) {
        *ltype = -2;
        return 1;
    }
    if (choice == 2) {
        *ltype = -3;
        return 1;
    }
    if (choice >= 3 && choice <= 7) {
        static const char *names[] = {"DASHED", "DOT", "HIDDEN", "CENTER", "PHANTOM"};
        const double *pats[] = {k_dashed, k_dotted, k_hidden, k_center, k_phantom};
        static const int counts[] = {2, 2, 2, 4, 6};
        int slot = choice - 3;
        int at = ucad_ltype_ensure(drawing, names[slot], pats[slot], counts[slot]);
        if (at < 0) {
            return 0;
        }
        *ltype = at;
        return 1;
    }
    return custom_ltype_index(drawing, choice - 8, ltype);
}

static int weight_from_choice(int choice, int *weight)
{
    if (choice == 0) {
        *weight = -1;
        return 1;
    }
    if (choice == 1) {
        *weight = -2;
        return 1;
    }
    if (choice == 2) {
        *weight = -3;
        return 1;
    }
    int index = choice - 3;
    int value = ucad_lineweight_standard_at(index);
    if (value == -9999) {
        return 0;
    }
    *weight = value;
    return 1;
}

void ucad_line_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n)
{
    if (menu == UCAD_LINE_MENU_COLOR) {
        int color = 256;
        if (!color_from_choice(choice, &color)) {
            copy_text(out, out_n, "");
            return;
        }
        color_display(color, -1, out, out_n);
        return;
    }
    if (menu == UCAD_LINE_MENU_LTYPE) {
        static const char *labels[] = {"ByLayer", "ByBlock", "Continuous", "Dashed", "Dotted",
                                       "Hidden",  "Center",  "Phantom"};
        if (choice >= 0 && choice < 8) {
            copy_text(out, out_n, labels[choice]);
            return;
        }
        int index = -1;
        if (!custom_ltype_index(drawing, choice - 8, &index)) {
            copy_text(out, out_n, "");
            return;
        }
        pretty_ltype_name(drawing->ltypes[index].name, out, out_n);
        return;
    }
    if (menu == UCAD_LINE_MENU_WEIGHT) {
        int weight = -1;
        if (!weight_from_choice(choice, &weight)) {
            copy_text(out, out_n, "");
            return;
        }
        weight_display(weight, out, out_n);
        return;
    }
    copy_text(out, out_n, "");
}

static int color_choice_of(int color, int truecolor)
{
    if (truecolor >= 0) {
        return -1;
    }
    if (color == 256) {
        return 0;
    }
    if (color == 0) {
        return 1;
    }
    if (color >= 1 && color <= 255) {
        return color + 1;
    }
    return -1;
}

static int weight_choice_of(int weight)
{
    if (weight == -1) {
        return 0;
    }
    if (weight == -2) {
        return 1;
    }
    if (weight == -3) {
        return 2;
    }
    int count = ucad_lineweight_standard_count();
    for (int i = 0; i < count; i++) {
        if (ucad_lineweight_standard_at(i) == weight) {
            return 3 + i;
        }
    }
    return -1;
}

int ucad_line_choice_selected(const UcadDrawing *drawing, int menu)
{
    if (!drawing) {
        return 0;
    }
    LineSeen seen;
    int selected = line_seen(drawing, &seen);
    if (menu == UCAD_LINE_MENU_COLOR) {
        if (selected) {
            if (seen.color_varies) {
                return -1;
            }
            return color_choice_of(seen.color, seen.truecolor);
        }
        return color_choice_of(drawing->line_color, -1);
    }
    if (menu == UCAD_LINE_MENU_LTYPE) {
        int ltype = selected ? seen.ltype : drawing->line_ltype;
        if (selected && seen.ltype_varies) {
            return -1;
        }
        if (ltype == -1) {
            return 0;
        }
        if (ltype == -2) {
            return 1;
        }
        if (ltype == -3) {
            return 2;
        }
        if (ltype >= 0 && drawing->ltypes && ltype < drawing->ltype_count) {
            const char *name = drawing->ltypes[ltype].name;
            int named = named_ltype_choice(name);
            if (named >= 0) {
                return named;
            }
            if (ltype_is_custom(name)) {
                int nth = 0;
                for (int i = 0; i < ltype; i++) {
                    if (ltype_is_custom(drawing->ltypes[i].name)) {
                        nth++;
                    }
                }
                return 8 + nth;
            }
        }
        return -1;
    }
    if (menu == UCAD_LINE_MENU_WEIGHT) {
        if (selected && seen.weight_varies) {
            return -1;
        }
        return weight_choice_of(selected ? seen.weight : drawing->line_weight);
    }
    return 0;
}

static int apply_color_selection(UcadDrawing *drawing, int color)
{
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_stroke(entity)) {
            continue;
        }
        if (entity->color != color || entity->truecolor != -1) {
            entity->color = color;
            entity->truecolor = -1;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

static int apply_ltype_selection(UcadDrawing *drawing, int ltype)
{
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_stroke(entity)) {
            continue;
        }
        if (entity->ltype != ltype) {
            entity->ltype = ltype;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

static int apply_weight_selection(UcadDrawing *drawing, int weight)
{
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_stroke(entity)) {
            continue;
        }
        if (entity->weight != weight) {
            entity->weight = weight;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

/* A millimetre width is invisible while $LWDISPLAY is off. Turn it on so the stroke updates. */
static void reveal_lineweight(UcadDrawing *drawing, int weight)
{
    if (!drawing || weight < 0 || drawing->lwdisplay) {
        return;
    }
    drawing->lwdisplay = 1;
    drawing->modified = 1;
}

int ucad_line_apply_choice(UcadDrawing *drawing, int menu, int choice)
{
    if (!drawing) {
        return 0;
    }
    LineSeen seen;
    int selected = line_seen(drawing, &seen);
    if (menu == UCAD_LINE_MENU_COLOR) {
        int color = 256;
        if (!color_from_choice(choice, &color)) {
            return 0;
        }
        if (selected) {
            return apply_color_selection(drawing, color);
        }
        return ucad_line_set_color(drawing, color);
    }
    if (menu == UCAD_LINE_MENU_LTYPE) {
        int ltype = -1;
        if (!ltype_from_choice(drawing, choice, &ltype)) {
            return 0;
        }
        if (selected) {
            return apply_ltype_selection(drawing, ltype);
        }
        return ucad_line_set_ltype(drawing, ltype);
    }
    if (menu == UCAD_LINE_MENU_WEIGHT) {
        int weight = -1;
        if (!weight_from_choice(choice, &weight)) {
            return 0;
        }
        int ok = selected ? apply_weight_selection(drawing, weight) : ucad_line_set_weight(drawing, weight);
        if (ok) {
            reveal_lineweight(drawing, weight);
        }
        return ok;
    }
    return 0;
}

int ucad_line_swatch(const UcadDrawing *drawing, unsigned *rgb)
{
    if (!drawing || !rgb) {
        return 0;
    }
    LineSeen seen;
    int selected = line_seen(drawing, &seen);
    int color = drawing->line_color;
    int truecolor = -1;
    if (selected) {
        if (seen.color_varies) {
            return 0;
        }
        color = seen.color;
        truecolor = seen.truecolor;
    }
    if (truecolor >= 0) {
        *rgb = (unsigned)truecolor & 0xFFFFFFu;
        return 1;
    }
    if (color >= 1 && color <= 255) {
        int red = 255;
        int green = 255;
        int blue = 255;
        ucad_aci_rgb(color, &red, &green, &blue);
        *rgb = ((unsigned)red << 16) | ((unsigned)green << 8) | (unsigned)blue;
        return 1;
    }
    return 0;
}

void ucad_line_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    static const char *values[] = {"ByLayer", "ByBlock", "Continuous", "Default", "*VARIES*", "2.11 mm"};
    float widest = 0.0f;
    for (int i = 0; i < 6; i++) {
        float text_w = ucad_text_width(values[i], value_scale);
        if (text_w > widest) {
            widest = text_w;
        }
    }
    float swatch = value_h + 3.0f * scale + ucad_text_width("255", value_scale);
    if (swatch > widest) {
        widest = swatch;
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    UcadUnitsBoxes text;
    ucad_text_boxes(scale, card_x, &text);
    if (text.box_w > box_w) {
        box_w = text.box_w;
    }
    static const char *row_labels[] = {"Color: ", "Linetype: ", "Lineweight: ", "Linetype scale: "};
    float label_w = 0.0f;
    for (int i = 0; i < 4; i++) {
        float text_w = ucad_text_width(row_labels[i], text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Line", text_scale);
    float section = card_x + pad + text_h + ucad_text_width("Appearance", text_scale);
    float scale_label = card_x + pad + text_h + ucad_text_width("Scale", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    if (section + pad > right) {
        right = section + pad;
    }
    if (scale_label + pad > right) {
        right = scale_label + pad;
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

static int line_edit_section(int kind)
{
    if (kind == UCAD_LINE_LTSCALE) {
        return UCAD_LINE_OPEN_SCALE;
    }
    return 0;
}

static int line_menu_section(int menu)
{
    if (menu == UCAD_LINE_MENU_COLOR || menu == UCAD_LINE_MENU_LTYPE || menu == UCAD_LINE_MENU_WEIGHT) {
        return UCAD_LINE_OPEN_APPEAR;
    }
    return 0;
}

static void resume_line_command(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    if (shell->text_phase != 0) {
        shell->command_open = 1;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        ucad_text_prompt(shell, shell->status, sizeof shell->status);
        return;
    }
    if (shell->draw_mode == UCAD_DRAW_NONE && shell->pick_phase == UCAD_PICK_NONE && shell->close_phase == 0 &&
        shell->label_phase == 0 && shell->units_phase == 0 && shell->layer_delete_phase == 0) {
        snprintf(shell->status, sizeof shell->status, "Ready");
    }
}

static void line_insert(UcadShell *shell, char ch)
{
    if (shell->line_len >= (int)sizeof shell->line_text - 1) {
        return;
    }
    int caret = shell->line_caret;
    if (caret < 0 || caret > shell->line_len) {
        caret = shell->line_len;
    }
    memmove(shell->line_text + caret + 1, shell->line_text + caret, (size_t)(shell->line_len - caret + 1));
    shell->line_text[caret] = ch;
    shell->line_len++;
    shell->line_caret = caret + 1;
}

static void begin_line_edit(UcadShell *shell, const UcadDrawing *drawing, int kind)
{
    char text[32];
    ucad_line_value_text(drawing, kind, text, sizeof text);
    char *end = NULL;
    double number = text[0] ? strtod(text, &end) : 0.0;
    if (!text[0] || !end || *end != 0 || !isfinite(number)) {
        text[0] = 0;
    }
    snprintf(shell->line_text, sizeof shell->line_text, "%s", text);
    shell->line_len = (int)strlen(shell->line_text);
    shell->line_caret = shell->line_len;
    shell->line_edit = kind;
    shell->line_menu = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static int write_scale_selection(UcadDrawing *drawing, double number)
{
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_stroke(entity)) {
            continue;
        }
        if (!same_number(entity->ltscale, number)) {
            entity->ltscale = number;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

static int commit_line_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->line_edit) {
        return 1;
    }
    char *end = NULL;
    double number = shell->line_text[0] ? strtod(shell->line_text, &end) : 0.0;
    int parsed = shell->line_text[0] && end && *end == 0 && isfinite(number);
    LineSeen seen;
    int selected = line_seen(drawing, &seen);
    int ok = 0;
    if (!parsed) {
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    } else if (!(number > 0.0)) {
        snprintf(shell->status, sizeof shell->status, "Linetype scale must be positive");
    } else if (selected) {
        ok = write_scale_selection(drawing, number);
    } else {
        ok = ucad_line_set_ltscale(drawing, number);
        if (!ok) {
            snprintf(shell->status, sizeof shell->status, "Linetype scale must be positive");
        }
    }
    if (ok) {
        shell->line_edit = 0;
        resume_line_command(shell);
    }
    return ok;
}

static void open_line_color(UcadShell *shell)
{
    shell->line_edit = 0;
    shell->units_menu = 0;
    shell->hatch_menu = 0;
    shell->text_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    shell->line_menu = 0;
    if (shell->palette_on == 4) {
        shell->palette_on = 0;
        return;
    }
    shell->palette_on = 4;
}

static void open_line_menu(UcadShell *shell, const UcadDrawing *drawing, int menu)
{
    shell->line_edit = 0;
    shell->units_menu = 0;
    shell->hatch_menu = 0;
    shell->text_menu = 0;
    shell->dims_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    if (shell->palette_on == 4) {
        shell->palette_on = 0;
    }
    if (shell->line_menu == menu) {
        shell->line_menu = 0;
        return;
    }
    shell->line_menu = menu;
    int selected = ucad_line_choice_selected(drawing, menu);
    int count = ucad_line_choice_count(drawing, menu);
    shell->line_scroll = selected;
    if (shell->line_scroll > count - 1) {
        shell->line_scroll = count - 1;
    }
    if (shell->line_scroll < 0) {
        shell->line_scroll = 0;
    }
}

void ucad_line_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy)
{
    if (!shell || !shell->line_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->line_scroll--;
    } else {
        shell->line_scroll++;
    }
    int count = ucad_line_choice_count(drawing, shell->line_menu);
    if (shell->line_scroll > count - 1) {
        shell->line_scroll = count - 1;
    }
    if (shell->line_scroll < 0) {
        shell->line_scroll = 0;
    }
}

void ucad_line_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_LINE_CHOICE) {
        int menu = shell->line_menu;
        if (shell->palette_on == 4) {
            menu = UCAD_LINE_MENU_COLOR;
        }
        if (ucad_line_apply_choice(drawing, menu, hit->value)) {
            shell->line_menu = 0;
            if (shell->palette_on == 4) {
                shell->palette_on = 0;
            }
        }
        return;
    }
    if (hit->part == UCAD_LINE_DISMISS) {
        shell->line_menu = 0;
        shell->line_edit = 0;
        return;
    }
    if (shell->line_edit && hit->part != shell->line_edit) {
        if (!commit_line_edit(shell, drawing)) {
            shell->line_edit = 0;
        }
    }
    int bit = 0;
    if (hit->part == UCAD_LINE_APPEAR) {
        bit = UCAD_LINE_OPEN_APPEAR;
    } else if (hit->part == UCAD_LINE_SCALE) {
        bit = UCAD_LINE_OPEN_SCALE;
    }
    if (bit) {
        shell->line_open ^= bit;
        if (!(shell->line_open & bit) && line_menu_section(shell->line_menu) == bit) {
            shell->line_menu = 0;
        }
        if (!(shell->line_open & bit) && bit == UCAD_LINE_OPEN_APPEAR && shell->palette_on == 4) {
            shell->palette_on = 0;
        }
        if (!(shell->line_open & bit) && line_edit_section(shell->line_edit) == bit) {
            shell->line_edit = 0;
        }
        return;
    }
    if (hit->part == UCAD_LINE_LTSCALE) {
        begin_line_edit(shell, drawing, hit->part);
        return;
    }
    int menu = ucad_line_menu_for(hit->part);
    if (menu == UCAD_LINE_MENU_COLOR) {
        open_line_color(shell);
        return;
    }
    if (menu) {
        open_line_menu(shell, drawing, menu);
        return;
    }
    shell->line_menu = 0;
}

int ucad_line_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->line_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->line_menu) {
            shell->line_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    if (is_text) {
        int digit = text >= '0' && text <= '9';
        int dot = text == '.';
        int minus = text == '-' && shell->line_caret == 0;
        if (!digit && !dot && !minus) {
            return 1;
        }
        if (dot) {
            for (int i = 0; i < shell->line_len; i++) {
                if (shell->line_text[i] == '.') {
                    return 1;
                }
            }
        }
        if (minus) {
            for (int i = 0; i < shell->line_len; i++) {
                if (shell->line_text[i] == '-') {
                    return 1;
                }
            }
        }
        line_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->line_edit = 0;
        resume_line_command(shell);
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_line_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->line_caret > 0) {
            int caret = shell->line_caret;
            memmove(shell->line_text + caret - 1, shell->line_text + caret, (size_t)(shell->line_len - caret + 1));
            shell->line_caret = caret - 1;
            shell->line_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_DELETE) {
        if (shell->line_caret >= 0 && shell->line_caret < shell->line_len) {
            memmove(shell->line_text + shell->line_caret, shell->line_text + shell->line_caret + 1,
                    (size_t)(shell->line_len - shell->line_caret));
            shell->line_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->line_caret > 0) {
        shell->line_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->line_caret < shell->line_len) {
        shell->line_caret++;
        return 1;
    }
    return 1;
}

void ucad_line_reveal_selection(UcadShell *shell, const UcadDrawing *drawing)
{
    if (!shell || !drawing) {
        return;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        if (selected_stroke(&drawing->entities[i])) {
            ucad_shell_show_line(shell);
            return;
        }
    }
}

static int reserved_name(const char *name)
{
    return same_word(name, "bylayer") || same_word(name, "byblock") || same_word(name, "continuous") ||
           same_word(name, "solid") || same_word(name, "cont") || same_word(name, "dashed") ||
           same_word(name, "dash") || same_word(name, "dotted") || same_word(name, "dot") ||
           same_word(name, "hidden") || same_word(name, "center") || same_word(name, "phantom");
}

static int builtin_pattern(const char *name, const char **stored, const double **dash, int *ndash, const char **label)
{
    if (same_word(name, "dashed") || same_word(name, "dash")) {
        *stored = "DASHED";
        *dash = k_dashed;
        *ndash = 2;
        *label = "Dashed";
        return 1;
    }
    if (same_word(name, "dotted") || same_word(name, "dot")) {
        *stored = "DOT";
        *dash = k_dotted;
        *ndash = 2;
        *label = "Dotted";
        return 1;
    }
    if (same_word(name, "hidden")) {
        *stored = "HIDDEN";
        *dash = k_hidden;
        *ndash = 2;
        *label = "Hidden";
        return 1;
    }
    if (same_word(name, "center")) {
        *stored = "CENTER";
        *dash = k_center;
        *ndash = 4;
        *label = "Center";
        return 1;
    }
    if (same_word(name, "phantom")) {
        *stored = "PHANTOM";
        *dash = k_phantom;
        *ndash = 6;
        *label = "Phantom";
        return 1;
    }
    return 0;
}

int ucad_line_set_ltype_name(UcadDrawing *drawing, const char *name)
{
    if (!drawing || !name || !name[0]) {
        return 0;
    }
    if (same_word(name, "bylayer")) {
        return ucad_line_set_ltype(drawing, -1);
    }
    if (same_word(name, "byblock")) {
        return ucad_line_set_ltype(drawing, -2);
    }
    if (same_word(name, "continuous") || same_word(name, "solid") || same_word(name, "cont")) {
        return ucad_line_set_ltype(drawing, -3);
    }
    const char *stored = NULL;
    const double *dash = NULL;
    int ndash = 0;
    const char *label = NULL;
    if (builtin_pattern(name, &stored, &dash, &ndash, &label)) {
        (void)label;
        int at = ucad_ltype_ensure(drawing, stored, dash, ndash);
        if (at < 0) {
            return 0;
        }
        return ucad_line_set_ltype(drawing, at);
    }
    int at = ucad_ltype_find(drawing, name);
    if (at < 0) {
        return 0;
    }
    return ucad_line_set_ltype(drawing, at);
}

static int parse_pattern(const char *text, double *dash, int cap, int *ndash)
{
    if (!text || !dash || !ndash || cap <= 0) {
        return 0;
    }
    const char *p = text;
    while (*p == ' ') {
        p++;
    }
    if (!*p) {
        return 0;
    }
    int n = 0;
    while (*p) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        char *end = NULL;
        double value = strtod(p, &end);
        if (end == p || !isfinite(value)) {
            return 0;
        }
        if (n >= cap) {
            return 0;
        }
        dash[n++] = value;
        p = end;
        while (*p == ' ') {
            p++;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == 0) {
            break;
        }
        return 0;
    }
    if (n <= 0) {
        return 0;
    }
    *ndash = n;
    return 1;
}

static void show_line_status(UcadShell *shell, const char *label)
{
    ucad_shell_show_line(shell);
    snprintf(shell->status, sizeof shell->status, "Linetype %s", label);
}

void ucad_lstyle_command(UcadShell *shell, UcadDrawing *drawing, const char *argument)
{
    if (!shell) {
        return;
    }
    const char *text = argument ? argument : "";
    while (*text == ' ') {
        text++;
    }
    if (!text[0]) {
        if (!drawing) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        ucad_shell_show_line(shell);
        snprintf(shell->status, sizeof shell->status, "Line");
        return;
    }
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    char name[256];
    int n = 0;
    while (text[n] && text[n] != ' ') {
        if (n >= (int)sizeof name - 1) {
            snprintf(shell->status, sizeof shell->status, "Unknown linetype %s", text);
            return;
        }
        name[n] = text[n];
        n++;
    }
    name[n] = 0;
    const char *rest = text + n;
    while (*rest == ' ') {
        rest++;
    }
    if (!rest[0]) {
        if (same_word(name, "bylayer")) {
            ucad_line_set_ltype(drawing, -1);
            show_line_status(shell, "ByLayer");
            return;
        }
        if (same_word(name, "byblock")) {
            ucad_line_set_ltype(drawing, -2);
            show_line_status(shell, "ByBlock");
            return;
        }
        if (same_word(name, "continuous") || same_word(name, "solid") || same_word(name, "cont")) {
            ucad_line_set_ltype(drawing, -3);
            show_line_status(shell, "Continuous");
            return;
        }
        const char *stored = NULL;
        const double *dash = NULL;
        int ndash = 0;
        const char *label = NULL;
        if (builtin_pattern(name, &stored, &dash, &ndash, &label)) {
            int at = ucad_ltype_ensure(drawing, stored, dash, ndash);
            if (at < 0 || !ucad_line_set_ltype(drawing, at)) {
                snprintf(shell->status, sizeof shell->status, "Unknown linetype %s", name);
                return;
            }
            show_line_status(shell, label);
            return;
        }
        snprintf(shell->status, sizeof shell->status, "Unknown linetype %s", name);
        return;
    }
    if (reserved_name(name) || ucad_ltype_find(drawing, name) >= 0) {
        snprintf(shell->status, sizeof shell->status, "Linetype %s already exists", name);
        return;
    }
    double dash[64];
    int ndash = 0;
    if (!parse_pattern(rest, dash, 64, &ndash)) {
        snprintf(shell->status, sizeof shell->status, "Linetype pattern required");
        return;
    }
    int at = ucad_ltype_ensure(drawing, name, dash, ndash);
    if (at < 0 || !ucad_line_set_ltype(drawing, at)) {
        snprintf(shell->status, sizeof shell->status, "Linetype pattern required");
        return;
    }
    show_line_status(shell, name);
}
