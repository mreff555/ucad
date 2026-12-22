#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_text(char *out, size_t out_n, const char *text)
{
    if (!out || out_n == 0) {
        return;
    }
    snprintf(out, out_n, "%s", text ? text : "");
}

static int same_number(double a, double b)
{
    double scale = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
    if (scale < 1.0) {
        scale = 1.0;
    }
    return fabs(a - b) <= 1.0e-9 * scale;
}

static int selected_dim(const UcadEntity *entity)
{
    return entity && entity->selected && !entity->block_owned && entity->kind == UCAD_ENT_DIM;
}

typedef struct DimSeen {
    int count;
    double height;
    double arrow;
    double exo;
    int height_varies;
    int arrow_varies;
    int exo_varies;
} DimSeen;

static int dim_seen(const UcadDrawing *drawing, DimSeen *out)
{
    if (out) {
        memset(out, 0, sizeof *out);
        out->height = 1.0;
        out->arrow = 1.0;
        out->exo = 0.35;
    }
    if (!drawing || !drawing->entities || !out) {
        return 0;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!selected_dim(entity)) {
            continue;
        }
        if (out->count == 0) {
            out->height = entity->u3;
            out->arrow = entity->u4;
            out->exo = entity->u5;
        } else {
            if (!same_number(out->height, entity->u3)) {
                out->height_varies = 1;
            }
            if (!same_number(out->arrow, entity->u4)) {
                out->arrow_varies = 1;
            }
            if (!same_number(out->exo, entity->u5)) {
                out->exo_varies = 1;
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

static int current_layer_name(const char *name)
{
    return !name || !name[0] || (name[0] == '.' && name[1] == 0);
}

void ucad_dim_reset(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    drawing->dim_height = 1.0;
    drawing->dim_arrow = 1.0;
    drawing->dim_exo = 0.35;
    snprintf(drawing->dimlayer, sizeof drawing->dimlayer, ".");
}

int ucad_dim_set_height(UcadDrawing *drawing, double height)
{
    if (!drawing || !isfinite(height) || !(height > 0.0)) {
        return 0;
    }
    drawing->dim_height = height;
    return 1;
}

int ucad_dim_set_arrow(UcadDrawing *drawing, double size)
{
    if (!drawing || !isfinite(size) || !(size > 0.0)) {
        return 0;
    }
    drawing->dim_arrow = size;
    return 1;
}

int ucad_dim_set_exo(UcadDrawing *drawing, double offset)
{
    if (!drawing || !isfinite(offset) || offset < 0.0) {
        return 0;
    }
    drawing->dim_exo = offset;
    return 1;
}

int ucad_dim_set_layer(UcadDrawing *drawing, const char *name)
{
    if (!drawing) {
        return 0;
    }
    char stored[256];
    if (current_layer_name(name)) {
        snprintf(stored, sizeof stored, ".");
    } else {
        snprintf(stored, sizeof stored, "%s", name);
    }
    if (strcmp(drawing->dimlayer, stored) == 0) {
        return 1;
    }
    snprintf(drawing->dimlayer, sizeof drawing->dimlayer, "%s", stored);
    drawing->modified = 1;
    return 1;
}

int ucad_dim_row_count(int open_mask)
{
    int count = 3;
    if (open_mask & UCAD_DIM_OPEN_APPEAR) {
        count += 4;
    }
    if (open_mask & UCAD_DIM_OPEN_LAYER) {
        count += 1;
    }
    return count;
}

int ucad_dim_row_kind(int open_mask, int row)
{
    int at = 0;
    if (row == at++) {
        return 0;
    }
    if (row == at++) {
        return UCAD_DIM_APPEAR;
    }
    if (open_mask & UCAD_DIM_OPEN_APPEAR) {
        if (row == at++) {
            return UCAD_DIM_HEIGHT;
        }
        if (row == at++) {
            return UCAD_DIM_ARROW;
        }
        if (row == at++) {
            return UCAD_DIM_EXO;
        }
        if (row == at++) {
            return UCAD_DIM_UNITS;
        }
    }
    if (row == at++) {
        return UCAD_DIM_LAYER;
    }
    if (open_mask & UCAD_DIM_OPEN_LAYER) {
        if (row == at++) {
            return UCAD_DIM_DIMLAYER;
        }
    }
    return 0;
}

const char *ucad_dim_row_label(int kind)
{
    switch (kind) {
    case UCAD_DIM_APPEAR:
        return "Appearance";
    case UCAD_DIM_HEIGHT:
        return "Text height";
    case UCAD_DIM_ARROW:
        return "Arrow size";
    case UCAD_DIM_EXO:
        return "Extension offset";
    case UCAD_DIM_UNITS:
        return "Units";
    case UCAD_DIM_LAYER:
        return "Layer";
    case UCAD_DIM_DIMLAYER:
        return "Dimension layer";
    default:
        return "";
    }
}

static void number_text(double value, char *out, size_t out_n)
{
    snprintf(out, out_n, "%.6g", value);
}

void ucad_dim_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (!drawing) {
        return;
    }
    DimSeen seen;
    int selected = dim_seen(drawing, &seen);
    if (kind == UCAD_DIM_HEIGHT) {
        if (selected && seen.height_varies) {
            copy_varies(out, out_n);
            return;
        }
        number_text(selected ? seen.height : drawing->dim_height, out, out_n);
        return;
    }
    if (kind == UCAD_DIM_ARROW) {
        if (selected && seen.arrow_varies) {
            copy_varies(out, out_n);
            return;
        }
        number_text(selected ? seen.arrow : drawing->dim_arrow, out, out_n);
        return;
    }
    if (kind == UCAD_DIM_EXO) {
        if (selected && seen.exo_varies) {
            copy_varies(out, out_n);
            return;
        }
        number_text(selected ? seen.exo : drawing->dim_exo, out, out_n);
        return;
    }
    if (kind == UCAD_DIM_UNITS) {
        ucad_units_value_text(drawing, UCAD_UNITS_LTYPE, out, out_n);
        return;
    }
    if (kind == UCAD_DIM_DIMLAYER) {
        if (current_layer_name(drawing->dimlayer)) {
            copy_text(out, out_n, "Current");
            return;
        }
        copy_text(out, out_n, drawing->dimlayer);
    }
}

int ucad_dim_menu_for(int kind)
{
    if (kind == UCAD_DIM_DIMLAYER) {
        return UCAD_DIM_MENU_LAYER;
    }
    if (kind == UCAD_DIM_UNITS) {
        return UCAD_DIM_MENU_UNITS;
    }
    return 0;
}

int ucad_dim_choice_count(const UcadDrawing *drawing, int menu)
{
    if (menu == UCAD_DIM_MENU_UNITS) {
        return ucad_units_choice_count(UCAD_UNITS_MENU_LTYPE);
    }
    if (menu != UCAD_DIM_MENU_LAYER) {
        return 0;
    }
    int layers = drawing && drawing->layer_count > 0 ? drawing->layer_count : 0;
    return 1 + layers;
}

void ucad_dim_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (menu == UCAD_DIM_MENU_UNITS) {
        int lunits = drawing && drawing->lunits >= 1 && drawing->lunits <= 5 ? drawing->lunits : 2;
        ucad_units_choice_text(UCAD_UNITS_MENU_LTYPE, lunits, choice, out, out_n);
        return;
    }
    if (menu != UCAD_DIM_MENU_LAYER || choice < 0) {
        return;
    }
    if (choice == 0) {
        copy_text(out, out_n, "Current");
        return;
    }
    int index = choice - 1;
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return;
    }
    copy_text(out, out_n, drawing->layers[index].name);
}

int ucad_dim_choice_selected(const UcadDrawing *drawing, int menu)
{
    if (menu == UCAD_DIM_MENU_UNITS) {
        return ucad_units_choice_selected(drawing, UCAD_UNITS_MENU_LTYPE);
    }
    if (menu != UCAD_DIM_MENU_LAYER || !drawing) {
        return -1;
    }
    if (current_layer_name(drawing->dimlayer)) {
        return 0;
    }
    int index = ucad_layer_find(drawing, drawing->dimlayer);
    if (index < 0) {
        return -1;
    }
    return index + 1;
}

int ucad_dim_apply_choice(UcadDrawing *drawing, int menu, int choice)
{
    if (!drawing || choice < 0) {
        return 0;
    }
    if (menu == UCAD_DIM_MENU_UNITS) {
        return ucad_units_apply_choice(drawing, UCAD_UNITS_MENU_LTYPE, choice);
    }
    if (menu != UCAD_DIM_MENU_LAYER) {
        return 0;
    }
    if (choice == 0) {
        return ucad_dim_set_layer(drawing, ".");
    }
    int index = choice - 1;
    if (!drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    return ucad_dim_set_layer(drawing, drawing->layers[index].name);
}

void ucad_dim_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    static const char *values[] = {"*VARIES*", "Architectural", "0.000000", "Current"};
    float widest = 0.0f;
    for (int i = 0; i < 4; i++) {
        float text_w = ucad_text_width(values[i], value_scale);
        if (text_w > widest) {
            widest = text_w;
        }
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    static const char *row_labels[] = {"Text height: ", "Arrow size: ", "Extension offset: ", "Units: ",
                                       "Dimension layer: "};
    float label_w = 0.0f;
    for (int i = 0; i < 5; i++) {
        float text_w = ucad_text_width(row_labels[i], text_scale);
        if (text_w > label_w) {
            label_w = text_w;
        }
    }
    float box_x = card_x + pad + text_h + label_w;
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Dimensions", text_scale);
    float appear = card_x + pad + text_h + ucad_text_width("Appearance", text_scale);
    float layer = card_x + pad + text_h + ucad_text_width("Layer", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    if (appear + pad > right) {
        right = appear + pad;
    }
    if (layer + pad > right) {
        right = layer + pad;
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

static int dim_edit_section(int kind)
{
    if (kind == UCAD_DIM_HEIGHT || kind == UCAD_DIM_ARROW || kind == UCAD_DIM_EXO) {
        return UCAD_DIM_OPEN_APPEAR;
    }
    return 0;
}

static int dim_menu_section(int menu)
{
    if (menu == UCAD_DIM_MENU_UNITS) {
        return UCAD_DIM_OPEN_APPEAR;
    }
    if (menu == UCAD_DIM_MENU_LAYER) {
        return UCAD_DIM_OPEN_LAYER;
    }
    return 0;
}

static void resume_dim_command(UcadShell *shell)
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

static void dim_insert(UcadShell *shell, char ch)
{
    if (shell->dims_len >= (int)sizeof shell->dims_text - 1) {
        return;
    }
    int caret = shell->dims_caret;
    if (caret < 0 || caret > shell->dims_len) {
        caret = shell->dims_len;
    }
    memmove(shell->dims_text + caret + 1, shell->dims_text + caret, (size_t)(shell->dims_len - caret + 1));
    shell->dims_text[caret] = ch;
    shell->dims_len++;
    shell->dims_caret = caret + 1;
}

static void begin_dim_edit(UcadShell *shell, const UcadDrawing *drawing, int kind)
{
    char text[32];
    ucad_dim_value_text(drawing, kind, text, sizeof text);
    char *end = NULL;
    double number = text[0] ? strtod(text, &end) : 0.0;
    if (!text[0] || !end || *end != 0 || !isfinite(number)) {
        text[0] = 0;
    }
    snprintf(shell->dims_text, sizeof shell->dims_text, "%s", text);
    shell->dims_len = (int)strlen(shell->dims_text);
    shell->dims_caret = shell->dims_len;
    shell->dims_edit = kind;
    shell->dims_menu = 0;
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;
}

static int write_dim_selection(UcadDrawing *drawing, int kind, double number)
{
    int changed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!selected_dim(entity)) {
            continue;
        }
        double *field = &entity->u3;
        if (kind == UCAD_DIM_ARROW) {
            field = &entity->u4;
        } else if (kind == UCAD_DIM_EXO) {
            field = &entity->u5;
        }
        if (!same_number(*field, number)) {
            *field = number;
            changed = 1;
        }
    }
    if (changed) {
        drawing->modified = 1;
    }
    return 1;
}

static int commit_dim_edit(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !shell->dims_edit) {
        return 1;
    }
    int kind = shell->dims_edit;
    char *end = NULL;
    double number = shell->dims_text[0] ? strtod(shell->dims_text, &end) : 0.0;
    int parsed = shell->dims_text[0] && end && *end == 0 && isfinite(number);
    DimSeen seen;
    int selected = dim_seen(drawing, &seen);
    int ok = 0;
    if (!parsed) {
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    } else if (kind == UCAD_DIM_HEIGHT && !(number > 0.0)) {
        snprintf(shell->status, sizeof shell->status, "Text height must be positive");
    } else if (kind == UCAD_DIM_ARROW && !(number > 0.0)) {
        snprintf(shell->status, sizeof shell->status, "Arrow size must be positive");
    } else if (kind == UCAD_DIM_EXO && number < 0.0) {
        snprintf(shell->status, sizeof shell->status, "Extension offset must be 0 or greater");
    } else if (selected) {
        ok = write_dim_selection(drawing, kind, number);
    } else if (kind == UCAD_DIM_HEIGHT) {
        ok = ucad_dim_set_height(drawing, number);
    } else if (kind == UCAD_DIM_ARROW) {
        ok = ucad_dim_set_arrow(drawing, number);
    } else if (kind == UCAD_DIM_EXO) {
        ok = ucad_dim_set_exo(drawing, number);
    }
    if (!ok && parsed && shell->status[0] == 0) {
        snprintf(shell->status, sizeof shell->status, "Enter a number");
    }
    if (ok) {
        shell->dims_edit = 0;
        resume_dim_command(shell);
    }
    return ok;
}

static void open_dim_menu(UcadShell *shell, const UcadDrawing *drawing, int menu)
{
    shell->dims_edit = 0;
    shell->units_menu = 0;
    shell->hatch_menu = 0;
    shell->text_menu = 0;
    shell->line_menu = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    if (shell->dims_menu == menu) {
        shell->dims_menu = 0;
        return;
    }
    shell->dims_menu = menu;
    int selected = ucad_dim_choice_selected(drawing, menu);
    int count = ucad_dim_choice_count(drawing, menu);
    shell->dims_scroll = selected;
    if (shell->dims_scroll > count - 1) {
        shell->dims_scroll = count - 1;
    }
    if (shell->dims_scroll < 0) {
        shell->dims_scroll = 0;
    }
}

void ucad_dim_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy)
{
    if (!shell || !shell->dims_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->dims_scroll--;
    } else {
        shell->dims_scroll++;
    }
    int count = ucad_dim_choice_count(drawing, shell->dims_menu);
    if (shell->dims_scroll > count - 1) {
        shell->dims_scroll = count - 1;
    }
    if (shell->dims_scroll < 0) {
        shell->dims_scroll = 0;
    }
}

void ucad_dim_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_DIM_CHOICE) {
        int menu = shell->dims_menu;
        if (ucad_dim_apply_choice(drawing, menu, hit->value)) {
            shell->dims_menu = 0;
        }
        return;
    }
    if (hit->part == UCAD_DIM_DISMISS) {
        shell->dims_menu = 0;
        shell->dims_edit = 0;
        return;
    }
    if (shell->dims_edit && hit->part != shell->dims_edit) {
        if (!commit_dim_edit(shell, drawing)) {
            shell->dims_edit = 0;
        }
    }
    int bit = 0;
    if (hit->part == UCAD_DIM_APPEAR) {
        bit = UCAD_DIM_OPEN_APPEAR;
    } else if (hit->part == UCAD_DIM_LAYER) {
        bit = UCAD_DIM_OPEN_LAYER;
    }
    if (bit) {
        shell->dims_open ^= bit;
        if (!(shell->dims_open & bit) && dim_menu_section(shell->dims_menu) == bit) {
            shell->dims_menu = 0;
        }
        if (!(shell->dims_open & bit) && dim_edit_section(shell->dims_edit) == bit) {
            shell->dims_edit = 0;
        }
        return;
    }
    if (hit->part == UCAD_DIM_HEIGHT || hit->part == UCAD_DIM_ARROW || hit->part == UCAD_DIM_EXO) {
        begin_dim_edit(shell, drawing, hit->part);
        return;
    }
    int menu = ucad_dim_menu_for(hit->part);
    if (menu) {
        open_dim_menu(shell, drawing, menu);
        return;
    }
    shell->dims_menu = 0;
}

int ucad_dim_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    if (!shell->dims_edit) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->dims_menu) {
            shell->dims_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    if (is_text) {
        int digit = text >= '0' && text <= '9';
        int dot = text == '.';
        int minus = text == '-' && shell->dims_caret == 0;
        if (!digit && !dot && !minus) {
            return 1;
        }
        if (dot) {
            for (int i = 0; i < shell->dims_len; i++) {
                if (shell->dims_text[i] == '.') {
                    return 1;
                }
            }
        }
        if (minus) {
            for (int i = 0; i < shell->dims_len; i++) {
                if (shell->dims_text[i] == '-') {
                    return 1;
                }
            }
        }
        dim_insert(shell, (char)text);
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->dims_edit = 0;
        resume_dim_command(shell);
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        commit_dim_edit(shell, drawing);
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->dims_caret > 0) {
            int caret = shell->dims_caret;
            memmove(shell->dims_text + caret - 1, shell->dims_text + caret, (size_t)(shell->dims_len - caret + 1));
            shell->dims_caret = caret - 1;
            shell->dims_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_DELETE) {
        if (shell->dims_caret >= 0 && shell->dims_caret < shell->dims_len) {
            memmove(shell->dims_text + shell->dims_caret, shell->dims_text + shell->dims_caret + 1,
                    (size_t)(shell->dims_len - shell->dims_caret));
            shell->dims_len--;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && shell->dims_caret > 0) {
        shell->dims_caret--;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && shell->dims_caret < shell->dims_len) {
        shell->dims_caret++;
        return 1;
    }
    return 1;
}

void ucad_dim_reveal_selection(UcadShell *shell, const UcadDrawing *drawing)
{
    if (!shell || !drawing) {
        return;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        if (selected_dim(&drawing->entities[i])) {
            ucad_shell_show_dim(shell);
            return;
        }
    }
}

void ucad_dstyle_command(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell) {
        return;
    }
    if (!drawing) {
        snprintf(shell->status, sizeof shell->status, "No drawing");
        return;
    }
    ucad_shell_show_dim(shell);
    snprintf(shell->status, sizeof shell->status, "Dimensions");
}
