#include "ucad.h"

#include <stdio.h>
#include <string.h>

static float panel_text_scale(float scale)
{
    float text_scale = 2.0f * scale;
    if (text_scale < 1.0f) {
        text_scale = 1.0f;
    }
    return text_scale;
}

static const char *row_label(int kind)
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

int ucad_osnap_row_count(void)
{
    return 13;
}

int ucad_osnap_row_kind(int row)
{
    static const int kinds[] = {0,
                                UCAD_OSNAP_ROW_GRID,
                                UCAD_OSNAP_ROW_END,
                                UCAD_OSNAP_ROW_MID,
                                UCAD_OSNAP_ROW_CEN,
                                UCAD_OSNAP_ROW_GCE,
                                UCAD_OSNAP_ROW_NOD,
                                UCAD_OSNAP_ROW_QUA,
                                UCAD_OSNAP_ROW_INT,
                                UCAD_OSNAP_ROW_PER,
                                UCAD_OSNAP_ROW_TAN,
                                UCAD_OSNAP_ROW_NEA,
                                UCAD_OSNAP_ROW_PAR};
    if (row < 0 || row >= (int)(sizeof kinds / sizeof kinds[0])) {
        return 0;
    }
    return kinds[row];
}

int ucad_osnap_row_bit(int kind)
{
    switch (kind) {
    case UCAD_OSNAP_ROW_END:
        return UCAD_OSNAP_END;
    case UCAD_OSNAP_ROW_MID:
        return UCAD_OSNAP_MID;
    case UCAD_OSNAP_ROW_CEN:
        return UCAD_OSNAP_CEN;
    case UCAD_OSNAP_ROW_GCE:
        return UCAD_OSNAP_GCE;
    case UCAD_OSNAP_ROW_NOD:
        return UCAD_OSNAP_NOD;
    case UCAD_OSNAP_ROW_QUA:
        return UCAD_OSNAP_QUA;
    case UCAD_OSNAP_ROW_INT:
        return UCAD_OSNAP_INT;
    case UCAD_OSNAP_ROW_PER:
        return UCAD_OSNAP_PER;
    case UCAD_OSNAP_ROW_TAN:
        return UCAD_OSNAP_TAN;
    case UCAD_OSNAP_ROW_NEA:
        return UCAD_OSNAP_NEA;
    case UCAD_OSNAP_ROW_PAR:
        return UCAD_OSNAP_PAR;
    default:
        return 0;
    }
}

int ucad_osnap_switch_on(const UcadShell *shell, int kind)
{
    if (kind == UCAD_OSNAP_ROW_GRID) {
        return shell && shell->grid_on;
    }
    int bit = ucad_osnap_row_bit(kind);
    if (!shell || !bit) {
        return 0;
    }
    return shell->osnap_on && (shell->osnap_modes & bit) != 0;
}

void ucad_osnap_drop_point(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    shell->osnap_override = 0;
    shell->osnap_par = 0;
}

void ucad_osnap_add(UcadShell *shell, int bit)
{
    if (!shell || !bit || bit == UCAD_OSNAP_NONE) {
        return;
    }
    shell->osnap_modes |= bit;
    shell->osnap_on = 1;
}

void ucad_osnap_remove(UcadShell *shell, int bit)
{
    if (!shell || !bit || bit == UCAD_OSNAP_NONE) {
        return;
    }
    if (!shell->osnap_on) {
        shell->osnap_modes &= ~bit;
        return;
    }
    if ((shell->osnap_modes & bit) == 0) {
        return;
    }
    if ((shell->osnap_modes & ~bit) == 0) {
        /* The last active mode suspends object snap and stays remembered. */
        shell->osnap_on = 0;
        return;
    }
    shell->osnap_modes &= ~bit;
}

void ucad_osnap_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    static const int kinds[] = {UCAD_OSNAP_ROW_GRID, UCAD_OSNAP_ROW_END, UCAD_OSNAP_ROW_MID, UCAD_OSNAP_ROW_CEN,
                                UCAD_OSNAP_ROW_GCE,  UCAD_OSNAP_ROW_NOD, UCAD_OSNAP_ROW_QUA, UCAD_OSNAP_ROW_INT,
                                UCAD_OSNAP_ROW_PER,  UCAD_OSNAP_ROW_TAN, UCAD_OSNAP_ROW_NEA, UCAD_OSNAP_ROW_PAR};
    float label_w = 0.0f;
    for (int i = 0; i < 12; i++) {
        char label[40];
        snprintf(label, sizeof label, "%s: ", row_label(kinds[i]));
        float text_w = ucad_text_width(label, text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Object Snaps", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    out->row_h = text_h + 4.0f * scale;
    out->pad = pad;
    out->text_scale = text_scale;
    out->value_scale = value_scale;
    out->text_h = text_h;
    out->value_h = value_h;
    out->indent = 0.0f;
    out->box_x = box_x;
    out->box_w = box_w;
    out->box_h = value_h + 4.0f * scale;
    if (out->box_h > out->row_h - scale) {
        out->box_h = out->row_h - scale;
    }
    out->arrow = value_h;
    out->width = right - card_x;
}

void ucad_shell_show_osnap(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_OSNAP) {
            shell->panel_open = 1;
            shell->panel_reveal = i;
            return;
        }
    }
    if (shell->card_count >= UCAD_PANEL_CARDS) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_OSNAP;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
}

void ucad_osnap_click(UcadShell *shell, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_OSNAP_ROW_GRID) {
        shell->grid_on = !shell->grid_on;
        return;
    }
    int bit = ucad_osnap_row_bit(hit->part);
    if (!bit) {
        return;
    }
    if (ucad_osnap_switch_on(shell, hit->part)) {
        ucad_osnap_remove(shell, bit);
    } else {
        ucad_osnap_add(shell, bit);
    }
    if (!(shell->osnap_on && (shell->osnap_modes & UCAD_OSNAP_PAR))) {
        shell->osnap_par = 0;
    }
}

static int status_visible(const UcadShell *shell, int which)
{
    if (!shell) {
        return 1;
    }
    if (which < 0 || which >= UCAD_STATUS_COUNT) {
        return 0;
    }
    return shell->status_show[which] ? 1 : 0;
}

static void status_join(char *dest, size_t n, const char *piece)
{
    size_t len;
    if (!dest || !piece || !piece[0] || n == 0) {
        return;
    }
    len = strlen(dest);
    if (len >= n - 1) {
        return;
    }
    if (len > 0) {
        if (len + 4 >= n) {
            return;
        }
        memcpy(dest + len, "   ", 4);
        len += 3;
    }
    snprintf(dest + len, n - len, "%s", piece);
}

int ucad_osnap_icon(const UcadLayout *layout, const UcadView *view, const UcadShell *shell,
                    const UcadDrawing *drawing, float scale, int cursor_inside, double cursor_x, double cursor_y,
                    const char *backend, double fps, UcadOsnapIcon *out)
{
    char unit[64];
    char xy[64];
    char zoom[32];
    char api[48];
    char fps_text[32];
    int show_snap;
    float text_scale;
    float text_h;
    float prefix_w;
    float suffix_w;
    float gap;
    float arm;
    float tri_w;
    float total;
    float margin;
    float text_x;
    float text_y;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof *out);
    if (!layout || layout->status.h <= 0.0f || layout->status.w <= 0.0f) {
        return 0;
    }
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    text_scale = panel_text_scale(scale);
    text_h = 8.0f * text_scale;
    {
        double basis = scale > 0.0f ? (double)scale : 1.0;
        double ppu = view ? view->pixels_per_unit : 0.0;
        double percent = 100.0 * ppu / (UCAD_REFERENCE_LOGICAL_PX * basis);
        unit[0] = 0;
        xy[0] = 0;
        zoom[0] = 0;
        api[0] = 0;
        fps_text[0] = 0;
        if (status_visible(shell, UCAD_STATUS_UNITS)) {
            ucad_units_value_text(drawing, UCAD_UNITS_INSUNITS, unit, sizeof unit);
        }
        if (status_visible(shell, UCAD_STATUS_XY) && cursor_inside) {
            snprintf(xy, sizeof xy, "x %.4g   y %.4g", cursor_x, cursor_y);
        }
        if (status_visible(shell, UCAD_STATUS_ZOOM)) {
            snprintf(zoom, sizeof zoom, "%.4g%%", percent);
        }
        if (status_visible(shell, UCAD_STATUS_API) && backend && backend[0]) {
            snprintf(api, sizeof api, "%s", backend);
        }
        if (status_visible(shell, UCAD_STATUS_FPS)) {
            snprintf(fps_text, sizeof fps_text, "%.0f fps", fps);
        }
    }
    show_snap = status_visible(shell, UCAD_STATUS_SNAP);
    if (show_snap) {
        status_join(out->prefix, sizeof out->prefix, unit);
        status_join(out->prefix, sizeof out->prefix, xy);
        status_join(out->prefix, sizeof out->prefix, zoom);
        status_join(out->suffix, sizeof out->suffix, api);
        status_join(out->suffix, sizeof out->suffix, fps_text);
    } else {
        status_join(out->prefix, sizeof out->prefix, unit);
        status_join(out->prefix, sizeof out->prefix, xy);
        status_join(out->prefix, sizeof out->prefix, zoom);
        status_join(out->prefix, sizeof out->prefix, api);
        status_join(out->prefix, sizeof out->prefix, fps_text);
    }
    prefix_w = out->prefix[0] ? ucad_text_width(out->prefix, text_scale) : 0.0f;
    suffix_w = out->suffix[0] ? ucad_text_width(out->suffix, text_scale) : 0.0f;
    gap = ucad_text_width("   ", text_scale);
    arm = 4.0f * scale;
    if (arm < 3.0f) {
        arm = 3.0f;
    }
    tri_w = arm * 2.0f;
    if (gap < scale) {
        gap = scale;
    }
    total = prefix_w + suffix_w;
    if (show_snap) {
        total += tri_w;
        if (out->prefix[0]) {
            total += gap;
        }
        if (out->suffix[0]) {
            total += gap;
        }
    }
    margin = 12.0f * scale;
    text_x = layout->status.x + layout->status.w - margin - total;
    text_y = layout->status.y + (layout->status.h - text_h) * 0.5f;
    out->text_x = text_x;
    out->text_y = text_y;
    out->text_scale = text_scale;
    out->show_snap = show_snap;
    out->crossed = !shell || !shell->osnap_on || shell->osnap_modes == 0;
    if (!show_snap) {
        out->suffix_x = text_x + prefix_w;
        return 1;
    }
    {
        float hx = text_x + prefix_w;
        float after = text_x + prefix_w;
        float status_cy = layout->status.y + layout->status.h * 0.5f;
        float height = arm * 1.75f;
        float top = status_cy - height * 0.5f;
        float bot = top + height;
        float side = layout->status.h;
        float hit_x;
        if (out->prefix[0]) {
            hx += gap;
            after += gap;
        }
        hx += arm;
        after += tri_w;
        if (out->suffix[0]) {
            after += gap;
        }
        hit_x = hx - side * 0.5f;
        if (hit_x < layout->status.x) {
            hit_x = layout->status.x;
        }
        if (hit_x + side > layout->status.x + layout->status.w) {
            hit_x = layout->status.x + layout->status.w - side;
        }
        out->x = hit_x;
        out->y = layout->status.y;
        out->w = side;
        out->h = side;
        out->ax = hx;
        out->ay = top;
        out->bx = hx - arm;
        out->by = bot;
        out->cx = hx + arm;
        out->cy = bot;
        out->suffix_x = after;
    }
    return 1;
}

int ucad_status_osnap_click(UcadShell *shell, const UcadLayout *layout, const UcadView *view,
                            const UcadDrawing *drawing, float scale, int cursor_inside, double cursor_x,
                            double cursor_y, const char *backend, double fps, float x, float y)
{
    UcadOsnapIcon icon;
    if (!shell || !ucad_osnap_icon(layout, view, shell, drawing, scale, cursor_inside, cursor_x, cursor_y, backend,
                                   fps, &icon)) {
        return 0;
    }
    if (!icon.show_snap) {
        return 0;
    }
    if (x < icon.x || y < icon.y || x >= icon.x + icon.w || y >= icon.y + icon.h) {
        return 0;
    }
    ucad_shell_show_osnap(shell);
    return 1;
}
