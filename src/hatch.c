#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Predefined names and descriptions from AutoCAD acad.pat. */
typedef struct HatchPat {
    const char *name;
    const char *label;
} HatchPat;

static const HatchPat k_pats[] = {
    {"SOLID", "Solid fill"},
    {"ANGLE", "Angle steel"},
    {"ANSI31", "ANSI Iron, Brick, Stone masonry"},
    {"ANSI32", "ANSI Steel"},
    {"ANSI33", "ANSI Bronze, Brass, Copper"},
    {"ANSI34", "ANSI Plastic, Rubber"},
    {"ANSI35", "ANSI Fire brick, Refractory material"},
    {"ANSI36", "ANSI Marble, Slate, Glass"},
    {"ANSI37", "ANSI Lead, Zinc, Magnesium, Sound/Heat/Elec Insulation"},
    {"ANSI38", "ANSI Aluminum"},
    {"AR-B816", "8x16 Block elevation stretcher bond"},
    {"AR-B816C", "8x16 Block elevation stretcher bond with mortar joints"},
    {"AR-B88", "8x8 Block elevation stretcher bond"},
    {"AR-BRELM", "Standard brick elevation english bond with mortar joints"},
    {"AR-BRSTD", "Standard brick elevation stretcher bond"},
    {"AR-CONC", "Random dot and stone pattern"},
    {"AR-HBONE", "Standard brick herringbone pattern @ 45 degrees"},
    {"AR-PARQ1", "2x12 Parquet flooring: pattern of 12x12"},
    {"AR-RROOF", "Roof shingle texture"},
    {"AR-RSHKE", "Roof wood shake texture"},
    {"AR-SAND", "Random dot pattern"},
    {"BOX", "Box steel"},
    {"BRASS", "Brass material"},
    {"BRICK", "Brick or masonry-type surface"},
    {"BRSTONE", "Brick and stone"},
    {"CLAY", "Clay material"},
    {"CORK", "Cork material"},
    {"CROSS", "A series of crosses"},
    {"DASH", "Dashed lines"},
    {"DOLMIT", "Geological rock layering"},
    {"DOTS", "A series of dots"},
    {"EARTH", "Earth or ground (subterranean)"},
    {"ESCHER", "Escher pattern"},
    {"FLEX", "Flexible material"},
    {"GOST_GLASS", "glass material"},
    {"GOST_WOOD", "wood material"},
    {"GOST_GROUND", "ground"},
    {"GRASS", "Grass area"},
    {"GRATE", "Grated area"},
    {"GRAVEL", "Gravel pattern"},
    {"HEX", "Hexagons"},
    {"HONEY", "Honeycomb pattern"},
    {"HOUND", "Houndstooth check"},
    {"INSUL", "Insulation material"},
    {"ACAD_ISO02W100", "dashed line"},
    {"ACAD_ISO03W100", "dashed space line"},
    {"ACAD_ISO04W100", "long dashed dotted line"},
    {"ACAD_ISO05W100", "long dashed double dotted line"},
    {"ACAD_ISO06W100", "long dashed triplicate dotted line"},
    {"ACAD_ISO07W100", "dotted line"},
    {"ACAD_ISO08W100", "long dashed short dashed line"},
    {"ACAD_ISO09W100", "long dashed double-short-dashed line"},
    {"ACAD_ISO10W100", "dashed dotted line"},
    {"ACAD_ISO11W100", "double-dashed dotted line"},
    {"ACAD_ISO12W100", "dashed double-dotted line"},
    {"ACAD_ISO13W100", "double-dashed double-dotted line"},
    {"ACAD_ISO14W100", "dashed triplicate-dotted line"},
    {"ACAD_ISO15W100", "double-dashed triplicate-dotted line"},
    {"LINE", "Parallel horizontal lines"},
    {"MUDST", "Mud and sand"},
    {"NET", "Horizontal / vertical grid"},
    {"NET3", "Network pattern 0-60-120"},
    {"PLAST", "Plastic material"},
    {"PLASTI", "Plastic material"},
    {"SACNCR", "Concrete"},
    {"SQUARE", "Small aligned squares"},
    {"STARS", "Star of David"},
    {"STEEL", "Steel material"},
    {"SWAMP", "Swampy area"},
    {"TRANS", "Heat transfer material"},
    {"TRIANG", "Equilateral triangles"},
    {"ZIGZAG", "Staircase effect"},
};

static const char *k_orders[] = {
    "Do not assign",
    "Send to back",
    "Bring to front",
    "Send behind boundary",
    "Bring in front of boundary",
};

static int pat_count(void)
{
    return (int)(sizeof k_pats / sizeof k_pats[0]);
}

static int same_pat(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'a' && ca <= 'z') {
            ca = (unsigned char)(ca - 'a' + 'A');
        }
        if (cb >= 'a' && cb <= 'z') {
            cb = (unsigned char)(cb - 'a' + 'A');
        }
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static int pat_index(const char *name)
{
    int count = pat_count();
    for (int i = 0; i < count; i++) {
        if (same_pat(k_pats[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static int same_number(double a, double b)
{
    double scale = fabs(a) > 1.0 ? fabs(a) : 1.0;
    return fabs(a - b) <= 1.0e-9 * scale;
}

static double wrap_degrees(double degrees)
{
    degrees = fmod(degrees, 360.0);
    if (degrees < 0.0) {
        degrees += 360.0;
    }
    if (!(degrees < 360.0)) {
        degrees = 0.0;
    }
    return degrees;
}

static void copy_text(char *out, size_t out_n, const char *text)
{
    if (!out || out_n == 0) {
        return;
    }
    snprintf(out, out_n, "%s", text ? text : "");
}

void ucad_hatch_reset(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    snprintf(drawing->hatch_pattern, sizeof drawing->hatch_pattern, "ANSI31");
    drawing->hatch_scale = 1.0;
    drawing->hatch_angle = 0.0;
    drawing->hatch_bg = -1;
    drawing->hatch_trans = 0;
    drawing->hatch_assoc = 1;
    drawing->hatch_island = 1;
    drawing->hatch_order = 3;
    drawing->hatch_gap = 0.0;
}

int ucad_hatch_set_pattern(UcadDrawing *drawing, const char *name)
{
    int index = pat_index(name);
    if (!drawing || index < 0) {
        return 0;
    }
    if (strcmp(drawing->hatch_pattern, k_pats[index].name) == 0) {
        return 1;
    }
    snprintf(drawing->hatch_pattern, sizeof drawing->hatch_pattern, "%s", k_pats[index].name);
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_scale(UcadDrawing *drawing, double scale)
{
    if (!drawing || !isfinite(scale) || !(scale > 0.0)) {
        return 0;
    }
    if (same_number(drawing->hatch_scale, scale)) {
        return 1;
    }
    drawing->hatch_scale = scale;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_angle(UcadDrawing *drawing, double degrees)
{
    if (!drawing || !isfinite(degrees)) {
        return 0;
    }
    degrees = wrap_degrees(degrees);
    if (same_number(drawing->hatch_angle, degrees)) {
        return 1;
    }
    drawing->hatch_angle = degrees;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_bg(UcadDrawing *drawing, int aci)
{
    if (!drawing || (aci != -1 && (aci < 1 || aci > 255))) {
        return 0;
    }
    if (drawing->hatch_bg == aci) {
        return 1;
    }
    drawing->hatch_bg = aci;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_trans(UcadDrawing *drawing, int value)
{
    if (!drawing || value < 0 || value > 90) {
        return 0;
    }
    if (drawing->hatch_trans == value) {
        return 1;
    }
    drawing->hatch_trans = value;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_assoc(UcadDrawing *drawing, int on)
{
    if (!drawing) {
        return 0;
    }
    on = on ? 1 : 0;
    if (drawing->hatch_assoc == on) {
        return 1;
    }
    drawing->hatch_assoc = on;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_island(UcadDrawing *drawing, int on)
{
    if (!drawing) {
        return 0;
    }
    on = on ? 1 : 0;
    if (drawing->hatch_island == on) {
        return 1;
    }
    drawing->hatch_island = on;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_order(UcadDrawing *drawing, int order)
{
    if (!drawing || order < 0 || order > 4) {
        return 0;
    }
    if (drawing->hatch_order == order) {
        return 1;
    }
    drawing->hatch_order = order;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_set_gap(UcadDrawing *drawing, double gap)
{
    if (!drawing || !isfinite(gap) || gap < 0.0) {
        return 0;
    }
    if (same_number(drawing->hatch_gap, gap)) {
        return 1;
    }
    drawing->hatch_gap = gap;
    drawing->modified = 1;
    return 1;
}

int ucad_hatch_row_count(int open_mask)
{
    int count = 3;
    if (open_mask & UCAD_HATCH_OPEN_APPEAR) {
        count += 4;
    }
    if (open_mask & UCAD_HATCH_OPEN_BEHAVE) {
        count += 5;
    }
    return count;
}

int ucad_hatch_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_HATCH_APPEAR;
    }
    if (open_mask & UCAD_HATCH_OPEN_APPEAR) {
        if (row == at++) {
            return UCAD_HATCH_PATTERN;
        }
        if (row == at++) {
            return UCAD_HATCH_SCALE;
        }
        if (row == at++) {
            return UCAD_HATCH_ANGLE;
        }
        if (row == at++) {
            return UCAD_HATCH_COLOR;
        }
    }
    if (row == at++) {
        return UCAD_HATCH_BEHAVE;
    }
    if (open_mask & UCAD_HATCH_OPEN_BEHAVE) {
        if (row == at++) {
            return UCAD_HATCH_TRANS;
        }
        if (row == at++) {
            return UCAD_HATCH_ASSOC;
        }
        if (row == at++) {
            return UCAD_HATCH_ISLAND;
        }
        if (row == at++) {
            return UCAD_HATCH_ORDER;
        }
        if (row == at++) {
            return UCAD_HATCH_GAP;
        }
    }
    return 0;
}

int ucad_hatch_menu_for(int kind)
{
    if (kind == UCAD_HATCH_PATTERN) {
        return UCAD_HATCH_MENU_PATTERN;
    }
    if (kind == UCAD_HATCH_COLOR) {
        return UCAD_HATCH_MENU_COLOR;
    }
    if (kind == UCAD_HATCH_ORDER) {
        return UCAD_HATCH_MENU_ORDER;
    }
    return 0;
}

int ucad_hatch_choice_count(int menu)
{
    if (menu == UCAD_HATCH_MENU_PATTERN) {
        return pat_count();
    }
    if (menu == UCAD_HATCH_MENU_COLOR) {
        return 256;
    }
    if (menu == UCAD_HATCH_MENU_ORDER) {
        return 5;
    }
    return 0;
}

void ucad_hatch_choice_text(int menu, int choice, char *out, size_t out_n)
{
    if (menu == UCAD_HATCH_MENU_PATTERN) {
        if (choice >= 0 && choice < pat_count()) {
            copy_text(out, out_n, k_pats[choice].name);
            return;
        }
    } else if (menu == UCAD_HATCH_MENU_COLOR) {
        if (choice == 0) {
            copy_text(out, out_n, "None");
            return;
        }
        if (choice >= 1 && choice <= 255) {
            if (out && out_n) {
                snprintf(out, out_n, "%d", choice);
            }
            return;
        }
    } else if (menu == UCAD_HATCH_MENU_ORDER) {
        if (choice >= 0 && choice < 5) {
            copy_text(out, out_n, k_orders[choice]);
            return;
        }
    }
    copy_text(out, out_n, "");
}

int ucad_hatch_choice_selected(const UcadDrawing *drawing, int menu)
{
    if (!drawing) {
        return 0;
    }
    if (menu == UCAD_HATCH_MENU_PATTERN) {
        int index = pat_index(drawing->hatch_pattern);
        return index >= 0 ? index : 0;
    }
    if (menu == UCAD_HATCH_MENU_COLOR) {
        return drawing->hatch_bg >= 1 && drawing->hatch_bg <= 255 ? drawing->hatch_bg : 0;
    }
    if (menu == UCAD_HATCH_MENU_ORDER) {
        return drawing->hatch_order >= 0 && drawing->hatch_order <= 4 ? drawing->hatch_order : 0;
    }
    return 0;
}

int ucad_hatch_apply_choice(UcadDrawing *drawing, int menu, int choice)
{
    if (menu == UCAD_HATCH_MENU_PATTERN) {
        if (choice < 0 || choice >= pat_count()) {
            return 0;
        }
        return ucad_hatch_set_pattern(drawing, k_pats[choice].name);
    }
    if (menu == UCAD_HATCH_MENU_COLOR) {
        return ucad_hatch_set_bg(drawing, choice == 0 ? -1 : choice);
    }
    if (menu == UCAD_HATCH_MENU_ORDER) {
        return ucad_hatch_set_order(drawing, choice);
    }
    return 0;
}

void ucad_hatch_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n)
{
    if (!drawing) {
        copy_text(out, out_n, "");
        return;
    }
    if (kind == UCAD_HATCH_PATTERN) {
        copy_text(out, out_n, drawing->hatch_pattern);
        return;
    }
    if (kind == UCAD_HATCH_SCALE) {
        if (out && out_n) {
            snprintf(out, out_n, "%.6g", drawing->hatch_scale);
        }
        return;
    }
    if (kind == UCAD_HATCH_ANGLE) {
        if (out && out_n) {
            snprintf(out, out_n, "%.6g", drawing->hatch_angle);
        }
        return;
    }
    if (kind == UCAD_HATCH_COLOR) {
        if (drawing->hatch_bg >= 1 && drawing->hatch_bg <= 255) {
            if (out && out_n) {
                snprintf(out, out_n, "%d", drawing->hatch_bg);
            }
            return;
        }
        copy_text(out, out_n, "None");
        return;
    }
    if (kind == UCAD_HATCH_TRANS) {
        if (out && out_n) {
            snprintf(out, out_n, "%d", drawing->hatch_trans);
        }
        return;
    }
    if (kind == UCAD_HATCH_ORDER) {
        int order = drawing->hatch_order;
        if (order < 0 || order > 4) {
            order = 0;
        }
        copy_text(out, out_n, k_orders[order]);
        return;
    }
    if (kind == UCAD_HATCH_GAP) {
        if (out && out_n) {
            snprintf(out, out_n, "%.6g", drawing->hatch_gap);
        }
        return;
    }
    copy_text(out, out_n, "");
}

void ucad_switch_geom(float box_x, float box_y, float box_w, float box_h, float scale, int on,
                      UcadSwitchGeom *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    /* Shorter than the value box. The track is 2.5 knob-widths and sits on the right. */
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
    float width = radius * 2.0f * 2.5f;
    if (box_w > 0.0f && width > box_w) {
        width = box_w;
    }
    float x = box_x + box_w - width;
    if (x < box_x) {
        x = box_x;
    }
    float y = box_y + (box_h - height) * 0.5f;
    float cx = on ? x + width - margin - radius : x + margin + radius;
    out->x = x;
    out->y = y;
    out->w = width;
    out->h = height;
    out->knob_x = cx;
    out->knob_y = y + height * 0.5f;
    out->knob_r = radius;
    out->track = on ? 0x3A3A3Au : 0u;
    out->knob = 0xFFFFFFu;
}
