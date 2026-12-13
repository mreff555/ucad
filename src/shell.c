#include "ucad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ucad_shell_init(UcadShell *shell)
{
    memset(shell, 0, sizeof(*shell));
    shell->osnap_on = 1;
    shell->osnap_modes = UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN;
    shell->grid_spacing = 1.0;
    shell->panel_reveal = -1;
    snprintf(shell->status, sizeof shell->status, "Ready");
}

static float snap(float logical, float scale)
{
    return roundf(logical * scale);
}

void ucad_layout_build(UcadLayout *layout, float width_px, float height_px, float scale,
                       int command_open, float panel_px)
{
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float activity = snap(48.0f, scale);
    float tabs = snap(35.0f, scale);
    float status = snap(22.0f, scale);
    float command = command_open ? snap(28.0f, scale) : 0.0f;
    if (activity > width_px) {
        activity = width_px;
    }
    if (tabs + status + command > height_px) {
        tabs = 0.0f;
        command = 0.0f;
    }
    float panel = panel_px > 0.0f ? panel_px : 0.0f;
    float room = width_px - activity;
    if (room < 0.0f) {
        room = 0.0f;
    }
    if (panel > room) {
        panel = room;
    }
    layout->scale = scale;
    layout->activity.x = 0.0f;
    layout->activity.y = 0.0f;
    layout->activity.w = activity;
    layout->activity.h = height_px - status;
    layout->tabs.x = activity;
    layout->tabs.y = 0.0f;
    layout->tabs.w = room - panel;
    layout->tabs.h = tabs;
    layout->status.x = 0.0f;
    layout->status.y = height_px - status;
    layout->status.w = width_px;
    layout->status.h = status;
    layout->command.x = activity;
    layout->command.y = height_px - status - command;
    layout->command.w = room - panel;
    layout->command.h = command;
    layout->viewport.x = activity;
    layout->viewport.y = tabs;
    layout->viewport.w = room - panel;
    layout->viewport.h = height_px - status - command - tabs;
    layout->panel.x = width_px - panel;
    layout->panel.y = 0.0f;
    layout->panel.w = panel;
    layout->panel.h = height_px - status;
    if (layout->viewport.w < 0.0f) {
        layout->viewport.w = 0.0f;
    }
    if (layout->viewport.h < 0.0f) {
        layout->viewport.h = 0.0f;
    }
    if (layout->tabs.w < 0.0f) {
        layout->tabs.w = 0.0f;
    }
    if (layout->command.w < 0.0f) {
        layout->command.w = 0.0f;
    }
    if (layout->activity.h < 0.0f) {
        layout->activity.h = 0.0f;
    }
    if (layout->panel.h < 0.0f) {
        layout->panel.h = 0.0f;
    }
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

static float panel_content_width(const UcadShell *shell, const UcadDrawing *drawing, float scale)
{
    float text_scale = panel_text_scale(scale);
    float text_h = 8.0f * text_scale;
    float widest = 0.0f;
    if (shell) {
        for (int i = 0; i < shell->card_count; i++) {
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
    float max_width = window_w - activity;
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

static int card_rows(const UcadDrawing *drawing, int kind, PanelRows *rows)
{
    if (kind != UCAD_CARD_STYLE) {
        memset(rows, 0, sizeof *rows);
        rows->weight_row = -1;
        return 0;
    }
    style_rows(drawing, rows);
    return rows->count;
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
    out->scroll = shell->panel_scroll;
    if (out->scroll < 0.0f) {
        out->scroll = 0.0f;
    }
    float content = 0.0f;
    int n = shell->card_count;
    if (n > 4) {
        n = 4;
    }
    float heights[4];
    for (int i = 0; i < n; i++) {
        PanelRows rows;
        int count = card_rows(drawing, shell->cards[i], &rows);
        float height = pad + (float)count * row_h + pad;
        if (height < out->header) {
            height = out->header;
        }
        heights[i] = height;
        content += height;
    }
    out->content_h = content;
    float view_h = out->h - out->header;
    if (view_h < 0.0f) {
        view_h = 0.0f;
    }
    out->gutter = content > view_h + 0.5f ? snap(10.0f, scale) : 0.0f;
    if (out->gutter > out->w) {
        out->gutter = out->w;
    }
    float body_w = out->w - out->gutter;
    float y = out->y + out->header - out->scroll;
    out->ncard = n;
    for (int i = 0; i < n; i++) {
        UcadCardGeom *card = &out->cards[i];
        PanelRows rows;
        card_rows(drawing, shell->cards[i], &rows);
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
}

static int point_in(float x, float y, float rx, float ry, float rw, float rh)
{
    return rw > 0.0f && rh > 0.0f && x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

int ucad_panel_hit(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, float x,
                   float y, UcadPanelHit *hit)
{
    if (hit) {
        hit->action = UCAD_PANEL_NONE;
        hit->card = -1;
    }
    UcadPanelGeom geom;
    ucad_panel_geometry(shell, layout, drawing, &geom);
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
    float scale = layout && layout->scale > 0.0f ? layout->scale : 1.0f;
    float grab = 6.0f * scale;
    if (x >= geom.x && x < geom.x + grab) {
        hit->action = UCAD_PANEL_DRAG;
        return 1;
    }
    float view_top = geom.y + geom.header;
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
    if (shell->card_count >= 4) {
        shell->panel_open = 1;
        return;
    }
    shell->cards[shell->card_count++] = UCAD_CARD_STYLE;
    shell->panel_open = 1;
    shell->panel_reveal = shell->card_count - 1;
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
}

void ucad_panel_close_card(UcadShell *shell, int index)
{
    if (!shell || index < 0 || index >= shell->card_count) {
        return;
    }
    memmove(&shell->cards[index], &shell->cards[index + 1],
            (size_t)(shell->card_count - index - 1) * sizeof shell->cards[0]);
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
    float view_h = geom.h - geom.header;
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

void ucad_panel_drag_to(UcadShell *shell, float window_w, float window_h, float scale, float edge_x)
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
    float width = window_w - edge_x;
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
    float view_top = geom.y + geom.header;
    float view_h = geom.h - geom.header;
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
    float tab_w = 160.0f * scale;
    float fit = layout->tabs.w / (float)count;
    if (tab_w > fit) {
        tab_w = fit;
    }
    if (x) {
        *x = layout->tabs.x + tab_w * (float)index;
    }
    if (y) {
        *y = layout->tabs.y;
    }
    if (w) {
        *w = tab_w;
    }
    if (h) {
        *h = layout->tabs.h;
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
    "close",
    "db",
    "gain",
    "help",
    "line",
    "new",
    "open",
    "osnap",
    "pan",
    "ppu",
    "rect",
    "rectangle",
    "save",
    "sens",
    "smooth",
    "snap",
    "trackpad",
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
    static const int bits[] = {UCAD_OSNAP_END, UCAD_OSNAP_MID, UCAD_OSNAP_CEN, UCAD_OSNAP_NOD,
                               UCAD_OSNAP_QUA, UCAD_OSNAP_INT, UCAD_OSNAP_PER, UCAD_OSNAP_NEA};
    static const char *names[] = {"end", "mid", "cen", "nod", "qua", "int", "per", "nea"};
    int first = 1;
    for (int i = 0; i < 8; i++) {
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
    } else if (strcmp(name, "line") == 0 || strcmp(name, "rect") == 0 || strcmp(name, "rectangle") == 0) {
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
    if (!shell->command_open || shell->caret != shell->command_len) {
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

int ucad_shell_key(UcadShell *shell, int key, int pressed)
{
    if (!pressed) {
        return UCAD_SHELL_IGNORED;
    }
    if (key == UCAD_KEY_SPACE) {
        if (!shell->command_open) {
            return UCAD_SHELL_IGNORED;
        }
        if (shell->draw_mode != UCAD_DRAW_NONE) {
            return UCAD_SHELL_SUBMIT;
        }
        insert_char(shell, ' ');
        return UCAD_SHELL_HANDLED;
    }
    if (!shell->command_open) {
        if (key == UCAD_KEY_RETURN && shell->draw_mode == UCAD_DRAW_NONE && shell->last_len > 0) {
            memcpy(shell->command, shell->last_command, sizeof shell->command);
            shell->command_len = shell->last_len;
            if (shell->command_len >= (int)sizeof shell->command) {
                shell->command_len = (int)sizeof shell->command - 1;
            }
            shell->command[shell->command_len] = 0;
            shell->caret = shell->command_len;
            return UCAD_SHELL_SUBMIT;
        }
        return UCAD_SHELL_IGNORED;
    }
    if (key == UCAD_KEY_ESCAPE) {
        int cancel = shell->draw_mode != UCAD_DRAW_NONE || shell->close_phase != 0;
        shell->close_phase = 0;
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        shell->draw_mode = UCAD_DRAW_NONE;
        shell->draw_points = 0;
        shell->osnap_override = 0;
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
        if (shell->close_phase) {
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

static int point_from_token(const char *token, int have_last, double last_x, double last_y, double *x,
                            double *y)
{
    const char *p = token;
    int relative = 0;
    if (*p == '@') {
        relative = 1;
        p++;
    }
    char *end = NULL;
    double a = strtod(p, &end);
    if (end == p) {
        return 0;
    }
    p = end;
    double b = 0.0;
    int polar = 0;
    if (*p == ',') {
        p++;
        b = strtod(p, &end);
        if (end == p) {
            return 0;
        }
        p = end;
        if (*p == ',') {
            p++;
            double z = strtod(p, &end);
            if (end == p || !isfinite(z)) {
                return 0;
            }
            p = end;
        }
    } else if (*p == '<') {
        polar = 1;
        p++;
        b = strtod(p, &end);
        if (end == p) {
            return 0;
        }
        p = end;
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
    shell->osnap_override = 0;
    shell->draw_anchor = drawing->ent_count;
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
    shell->osnap_override = 0;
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
    int override = osnap_keyword(token);
    if (override) {
        shell->osnap_override = override;
        return 1;
    }
    double x = 0.0;
    double y = 0.0;
    int got = point_from_token(token, shell->have_last, shell->last_x, shell->last_y, &x, &y);
    if (got < 0) {
        reopen_draw(shell, "No previous point.");
        return 0;
    }
    if (got == 0) {
        reopen_draw(shell, "Point or option keyword required.");
        return 0;
    }
    shell->osnap_override = 0;
    int ok = shell->draw_mode == UCAD_DRAW_RECT ? accept_rect_point(shell, drawing, x, y)
                                                : accept_line_point(shell, drawing, x, y);
    if (!ok) {
        reopen_draw(shell, "Out of memory");
        return 0;
    }
    return 1;
}

static void finish_blank_draw(UcadShell *shell)
{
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

static void feed_draw(UcadShell *shell, UcadDrawing *drawing, const char *text)
{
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
        finish_blank_draw(shell);
        return;
    }
    reopen_draw(shell, draw_prompt(shell));
}

void ucad_shell_pick(UcadShell *shell, UcadDrawing *drawing, double x, double y)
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
    shell->osnap_override = 0;
    int ok = shell->draw_mode == UCAD_DRAW_RECT ? accept_rect_point(shell, drawing, x, y)
                                                : accept_line_point(shell, drawing, x, y);
    if (!ok) {
        reopen_draw(shell, "Out of memory");
        return;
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
    if (argument && argument[0]) {
        feed_draw(shell, drawing, argument);
    } else {
        reopen_draw(shell, draw_prompt(shell));
    }
}

static int expand_user_path(const char *input, char *out, size_t out_n)
{
    if (!input || !out || out_n == 0) {
        return 0;
    }
    if (input[0] == '~' && (input[1] == '/' || input[1] == '\\' || input[1] == 0)) {
        const char *home = getenv("HOME");
#if defined(_WIN32)
        if (!home || !home[0]) {
            home = getenv("USERPROFILE");
        }
#endif
        if (home && home[0]) {
            int wrote = snprintf(out, out_n, "%s%s", home, input + 1);
            return wrote > 0 && (size_t)wrote < out_n;
        }
    }
    int wrote = snprintf(out, out_n, "%s", input);
    return wrote > 0 && (size_t)wrote < out_n;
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

static void finish_close(UcadShell *shell, UcadDrawing *drawing, int index)
{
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
}

static int save_drawing(UcadShell *shell, UcadDrawing *drawing, const char *source, int *unwritten_out)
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
    char error[512];
    int unwritten = 0;
    if (!ucad_dxf_save(drawing, dest, &unwritten, error, sizeof error)) {
        snprintf(shell->status, sizeof shell->status, "%s", error);
        return 0;
    }
    remember_file(drawing, dest);
    drawing->modified = 0;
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

static void begin_close(UcadShell *shell, UcadDrawing *drawing, int index)
{
    int count = shell->docs && shell->docs->count > 0 ? shell->docs->count : (drawing ? 1 : 0);
    if (count <= 0) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    if (index < 0 || index >= count) {
        snprintf(shell->status, sizeof shell->status, "No tab %d", index);
        return;
    }
    if (shell->docs && shell->docs->active != index && shell->docs->items[index].drawing.modified) {
        shell->draw_mode = UCAD_DRAW_NONE;
        shell->draw_points = 0;
        shell->osnap_override = 0;
        shell->docs->active = index;
    }
    UcadDrawing *target = doc_at(shell, drawing, index);
    if (!target) {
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

static void end_close_prompt(UcadShell *shell, const char *status)
{
    shell->close_phase = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
    snprintf(shell->status, sizeof shell->status, "%s", status);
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
        if (!save_drawing(shell, target, path, &unwritten)) {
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
        if (note[0]) {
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
    if (!save_drawing(shell, target, target->path, &unwritten)) {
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
    if (note[0]) {
        snprintf(shell->status, sizeof shell->status, "%s", note);
    }
}

void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale,
                       UcadDrawing *drawing, float view_w, float view_h)
{
    char buffer[sizeof shell->command];
    memcpy(buffer, shell->command, sizeof buffer);
    int drawing_command = shell->draw_mode != UCAD_DRAW_NONE;
    int closing = shell->close_phase != 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;

    if (!drawing_command && !closing) {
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
        }
    }

    if (closing) {
        answer_close(shell, drawing, buffer);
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
                 "help  line <x,y>...  rect <x,y> <x,y>  rectangle <x,y> <x,y>  snap <n|on|off>  osnap <modes|on|off>  new <file>  open <file>  save <file>  close  db <n>  zoom <%%|e|extents>  ppu <n>  pan <x> <y>  smooth <sec>  sens <n>  zoomfactor <n>  gain <n>  trackpad pan|zoom");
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
    if (strcmp(argv[0], "osnap") == 0) {
        if (argc > 1) {
            int modes = 0;
            int saw_mode = 0;
            int turn = -1;
            int clear = 0;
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
                    } else if (strcmp(part, "off") == 0) {
                        turn = 0;
                    } else if (strcmp(part, "none") == 0 || strcmp(part, "non") == 0) {
                        clear = 1;
                    } else {
                        int bit = osnap_keyword(part);
                        if (!bit || bit == UCAD_OSNAP_NONE) {
                            snprintf(shell->status, sizeof shell->status, "Unknown osnap mode: %s", part);
                            return;
                        }
                        modes |= bit;
                        saw_mode = 1;
                    }
                }
            }
            if (saw_mode) {
                shell->osnap_modes = modes;
                shell->osnap_on = turn == 0 ? 0 : 1;
            } else if (clear) {
                shell->osnap_modes = 0;
                shell->osnap_on = 0;
            } else if (turn == 0) {
                shell->osnap_on = 0;
            } else if (turn == 1) {
                shell->osnap_on = 1;
            }
        }
        char value[80];
        format_osnap(shell, value, sizeof value);
        snprintf(shell->status, sizeof shell->status, "Osnap %s", value);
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
        UcadDrawing *shown = drawing;
        if (shell->docs && shell->docs->count > 0 && shell->docs->active >= 0 &&
            shell->docs->active < shell->docs->count) {
            shown = &shell->docs->items[shell->docs->active].drawing;
        }
        if (!argument[0]) {
            if (shown && shown->name[0]) {
                snprintf(shell->status, sizeof shell->status, "%s", shown->name);
            } else {
                snprintf(shell->status, sizeof shell->status, "No drawing");
            }
            return;
        }
        UcadView *live = view;
        UcadDrawing *target = shown;
        int added = -1;
        if (shell->docs && shell->docs->count > 0) {
            int blank = target && !target->modified && !target->name[0] && ucad_drawing_model_count(target) == 0;
            if (!blank) {
                added = ucad_docs_add(shell->docs);
                if (added < 0) {
                    snprintf(shell->status, sizeof shell->status, "Too many drawings");
                    return;
                }
                shell->docs->active = added;
                target = &shell->docs->items[added].drawing;
                live = &shell->docs->items[added].view;
            } else if (shell->docs->active >= 0 && shell->docs->active < shell->docs->count) {
                live = &shell->docs->items[shell->docs->active].view;
            }
        } else if (!target) {
            snprintf(shell->status, sizeof shell->status, "No drawing");
            return;
        }
        char dest[512];
        if (!expand_user_path(argument, dest, sizeof dest)) {
            if (added >= 0) {
                ucad_docs_close(shell->docs, added);
            }
            snprintf(shell->status, sizeof shell->status, "Cannot open %s", argument);
            return;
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
            return;
        }
        target->modified = 0;
        ucad_drawing_fit_view(live, tune, target, view_w, view_h);
        ucad_drawing_status(target, shell->status, sizeof shell->status);
        ucad_shell_show_style(shell);
        return;
    }
    if (strcmp(argv[0], "save") == 0) {
        UcadDrawing *target = drawing;
        if (shell->docs && shell->docs->count > 0 && shell->docs->active >= 0 &&
            shell->docs->active < shell->docs->count) {
            target = &shell->docs->items[shell->docs->active].drawing;
        }
        const char *source = argument[0] ? argument : (target ? target->path : "");
        save_drawing(shell, target, source, NULL);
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
    if (strcmp(argv[0], "db") == 0) {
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
