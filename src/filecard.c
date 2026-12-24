#include "ucad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <dirent.h>
#include <sys/stat.h>
#endif

int ucad_path_expand(const char *input, char *out, size_t out_n)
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

int ucad_file_row_count(int open_mask)
{
    return (open_mask & UCAD_FILE_OPEN_FILE) ? 9 : 3;
}

int ucad_file_row_kind(int open_mask, int row)
{
    if (row <= 0) {
        return 0;
    }
    if (row == 1) {
        return UCAD_FILE_PROJECT;
    }
    if (row == 2) {
        return UCAD_FILE_FILE;
    }
    if (!(open_mask & UCAD_FILE_OPEN_FILE)) {
        return 0;
    }
    switch (row) {
    case 3:
        return UCAD_FILE_OPEN;
    case 4:
        return UCAD_FILE_OPEN_BROWSE;
    case 5:
        return UCAD_FILE_SAVE;
    case 6:
        return UCAD_FILE_SAVE_BROWSE;
    case 7:
        return UCAD_FILE_FORMAT;
    case 8:
        return UCAD_FILE_TAGS;
    default:
        return 0;
    }
}

const char *ucad_file_row_label(int kind)
{
    if (kind == UCAD_FILE_PROJECT) {
        return "Project";
    }
    if (kind == UCAD_FILE_FILE) {
        return "File";
    }
    if (kind == UCAD_FILE_OPEN) {
        return "Open";
    }
    if (kind == UCAD_FILE_SAVE) {
        return "Save as";
    }
    if (kind == UCAD_FILE_FORMAT) {
        return "Format";
    }
    if (kind == UCAD_FILE_TAGS) {
        return "Tags";
    }
    if (kind == UCAD_FILE_OPEN_BROWSE || kind == UCAD_FILE_SAVE_BROWSE) {
        return "Browse";
    }
    return "";
}

void ucad_file_value_text(const UcadShell *shell, int kind, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (kind == UCAD_FILE_OPEN) {
        snprintf(out, out_n, "%s", shell && shell->file_open_text[0] ? shell->file_open_text : "");
        return;
    }
    if (kind == UCAD_FILE_SAVE) {
        snprintf(out, out_n, "%s", shell && shell->file_save_text[0] ? shell->file_save_text : "");
        return;
    }
    if (kind == UCAD_FILE_FORMAT) {
        snprintf(out, out_n, "%s", shell && shell->file_binary ? "Binary DXF" : "ASCII DXF");
        return;
    }
    if (kind == UCAD_FILE_TAGS) {
        snprintf(out, out_n, "%s", shell && shell->file_tags[0] ? shell->file_tags : "");
        return;
    }
    if (kind == UCAD_FILE_OPEN_BROWSE || kind == UCAD_FILE_SAVE_BROWSE) {
        snprintf(out, out_n, "Browse");
    }
}

int ucad_file_menu_for(int kind)
{
    if (kind == UCAD_FILE_FORMAT) {
        return UCAD_FILE_MENU_FORMAT;
    }
    return 0;
}

int ucad_file_choice_count(const UcadShell *shell, int menu)
{
    (void)shell;
    if (menu == UCAD_FILE_MENU_FORMAT) {
        return 2;
    }
    return 0;
}

void ucad_file_choice_text(int menu, int choice, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (menu == UCAD_FILE_MENU_FORMAT && choice == 0) {
        snprintf(out, out_n, "ASCII DXF");
        return;
    }
    if (menu == UCAD_FILE_MENU_FORMAT && choice == 1) {
        snprintf(out, out_n, "Binary DXF");
    }
}

int ucad_file_choice_selected(const UcadShell *shell, int menu)
{
    if (!shell) {
        return -1;
    }
    if (menu == UCAD_FILE_MENU_FORMAT && (shell->file_binary == 0 || shell->file_binary == 1)) {
        return shell->file_binary;
    }
    return -1;
}

void ucad_file_apply_choice(UcadShell *shell, int menu, int choice)
{
    if (!shell || choice < 0) {
        return;
    }
    if (menu == UCAD_FILE_MENU_FORMAT && (choice == 0 || choice == 1)) {
        shell->file_binary = choice;
        shell->file_menu = 0;
    }
}

void ucad_file_boxes(float scale, float card_x, UcadUnitsBoxes *out)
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
    float indent = text_h;
    static const char *values[] = {"Binary DXF", "ASCII DXF", "/Users/name/drawing-file.dxf"};
    float widest = 0.0f;
    for (int i = 0; i < 3; i++) {
        float text_w = ucad_text_width(values[i], value_scale);
        if (text_w > widest) {
            widest = text_w;
        }
    }
    float arrow = value_h;
    float inner = 4.0f * scale;
    float box_w = inner + widest + inner + arrow + inner;
    float open_span = indent + ucad_text_width("Save as: ", text_scale);
    float deep_span = indent * 2.0f + ucad_text_width("Format: ", text_scale);
    float tags_span = indent * 2.0f + ucad_text_width("Tags: ", text_scale);
    float label_span = open_span;
    if (deep_span > label_span) {
        label_span = deep_span;
    }
    if (tags_span > label_span) {
        label_span = tags_span;
    }
    float box_x = card_x + pad + label_span;
    float browse_w = inner + ucad_text_width("Browse", value_scale) + inner;
    if (browse_w > box_w) {
        browse_w = box_w;
    }
    float right = box_x + box_w + pad;
    float title = card_x + pad + ucad_text_width("Open/Save", text_scale);
    if (title + pad > right) {
        right = title + pad;
    }
    out->row_h = text_h + 4.0f * scale;
    out->pad = pad;
    out->text_scale = text_scale;
    out->value_scale = value_scale;
    out->text_h = text_h;
    out->value_h = value_h;
    out->indent = indent;
    out->box_x = box_x;
    out->box_w = box_w;
    out->box_h = value_h + 4.0f * scale;
    if (out->box_h > out->row_h - scale) {
        out->box_h = out->row_h - scale;
    }
    out->arrow = arrow;
    out->browse_w = browse_w;
    out->width = right - card_x;
}

void ucad_file_browse_rect(const UcadUnitsBoxes *boxes, float row_y, float scale, float *x, float *y, float *w,
                           float *h)
{
    if (!boxes) {
        return;
    }
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float box_y = row_y + boxes->text_h - boxes->value_h - 2.0f * scale;
    if (box_y < row_y) {
        box_y = row_y;
    }
    float bw = boxes->browse_w;
    if (bw > boxes->box_w) {
        bw = boxes->box_w;
    }
    if (bw < 1.0f) {
        bw = 1.0f;
    }
    if (x) {
        *x = boxes->box_x + boxes->box_w - bw;
    }
    if (y) {
        *y = box_y;
    }
    if (w) {
        *w = bw;
    }
    if (h) {
        *h = boxes->box_h;
    }
}

typedef struct FileField {
    char *text;
    int *len;
    int *caret;
    int cap;
} FileField;

static int file_field(UcadShell *shell, FileField *out)
{
    if (!shell || !out) {
        return 0;
    }
    if (shell->file_edit == UCAD_FILE_SAVE) {
        out->text = shell->file_save_text;
        out->len = &shell->file_save_len;
        out->caret = &shell->file_save_caret;
        out->cap = (int)sizeof shell->file_save_text;
        return 1;
    }
    if (shell->file_edit == UCAD_FILE_TAGS) {
        out->text = shell->file_tags;
        out->len = &shell->file_tags_len;
        out->caret = &shell->file_tags_caret;
        out->cap = (int)sizeof shell->file_tags;
        return 1;
    }
    if (shell->file_edit == UCAD_FILE_OPEN) {
        out->text = shell->file_open_text;
        out->len = &shell->file_open_len;
        out->caret = &shell->file_open_caret;
        out->cap = (int)sizeof shell->file_open_text;
        return 1;
    }
    return 0;
}

static void file_insert(UcadShell *shell, char ch)
{
    FileField field;
    if (!file_field(shell, &field) || *field.len >= field.cap - 1) {
        return;
    }
    int caret = *field.caret;
    if (caret < 0 || caret > *field.len) {
        caret = *field.len;
    }
    memmove(field.text + caret + 1, field.text + caret, (size_t)(*field.len - caret + 1));
    field.text[caret] = ch;
    *field.len += 1;
    *field.caret = caret + 1;
}

static void open_file_menu(UcadShell *shell, int menu)
{
    shell->file_edit = 0;
    shell->units_menu = 0;
    shell->hatch_menu = 0;
    shell->text_menu = 0;
    shell->line_menu = 0;
    shell->dims_menu = 0;
    if (shell->file_menu == menu) {
        shell->file_menu = 0;
        return;
    }
    shell->file_menu = menu;
    int selected = ucad_file_choice_selected(shell, menu);
    int count = ucad_file_choice_count(shell, menu);
    shell->file_scroll = selected;
    if (shell->file_scroll > count - 1) {
        shell->file_scroll = count - 1;
    }
    if (shell->file_scroll < 0) {
        shell->file_scroll = 0;
    }
}

#ifndef _WIN32
static int file_complete(UcadShell *shell)
{
    FileField field;
    if (!file_field(shell, &field) || shell->file_edit == UCAD_FILE_TAGS) {
        return 0;
    }
    int caret = *field.caret;
    if (caret < 0) {
        caret = 0;
    }
    if (caret > *field.len) {
        caret = *field.len;
    }
    char typed[512];
    if (caret >= (int)sizeof typed) {
        return 0;
    }
    memcpy(typed, field.text, (size_t)caret);
    typed[caret] = 0;
    char expanded[512];
    if (!ucad_path_expand(typed, expanded, sizeof expanded)) {
        return 0;
    }
    const char *slash = NULL;
    for (const char *scan = expanded; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            slash = scan;
        }
    }
    char dir[512];
    const char *name = expanded;
    if (!slash) {
        snprintf(dir, sizeof dir, ".");
    } else if (slash == expanded) {
        snprintf(dir, sizeof dir, "/");
        name = slash + 1;
    } else {
        size_t dlen = (size_t)(slash - expanded);
        if (dlen >= sizeof dir) {
            return 0;
        }
        memcpy(dir, expanded, dlen);
        dir[dlen] = 0;
        name = slash + 1;
    }
    DIR *dp = opendir(dir);
    if (!dp) {
        return 0;
    }
    size_t prefix_n = strlen(name);
    int dot_ok = name[0] == '.';
    char common[256];
    common[0] = 0;
    int matches = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        const char *entry = ent->d_name;
        if (strcmp(entry, ".") == 0 || strcmp(entry, "..") == 0) {
            continue;
        }
        if (entry[0] == '.' && !dot_ok) {
            continue;
        }
        if (strncmp(entry, name, prefix_n) != 0) {
            continue;
        }
        if (strlen(entry) >= sizeof common) {
            continue;
        }
        if (matches == 0) {
            snprintf(common, sizeof common, "%s", entry);
        } else {
            size_t i = 0;
            while (common[i] && entry[i] && common[i] == entry[i]) {
                i++;
            }
            common[i] = 0;
        }
        matches++;
    }
    closedir(dp);
    if (matches <= 0 || strncmp(common, name, prefix_n) != 0) {
        return 0;
    }
    if (matches == 1) {
        char full[768];
        int wrote = slash && slash == expanded ? snprintf(full, sizeof full, "/%s", common)
                                               : snprintf(full, sizeof full, "%s/%s", dir, common);
        if (wrote > 0 && (size_t)wrote < sizeof full) {
            struct stat st;
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode) && strlen(common) + 1 < sizeof common) {
                size_t n = strlen(common);
                common[n] = '/';
                common[n + 1] = 0;
            }
        }
    }
    if (strcmp(common, name) == 0) {
        return 0;
    }
    const char *typed_slash = NULL;
    for (const char *scan = typed; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            typed_slash = scan;
        }
    }
    size_t head = typed_slash ? (size_t)(typed_slash - typed) + 1 : 0;
    size_t common_n = strlen(common);
    size_t tail_n = (size_t)(*field.len - caret);
    if (head + common_n + tail_n >= (size_t)field.cap) {
        return 0;
    }
    char rebuilt[512];
    if (head + common_n + tail_n >= sizeof rebuilt) {
        return 0;
    }
    memcpy(rebuilt, typed, head);
    memcpy(rebuilt + head, common, common_n);
    memcpy(rebuilt + head + common_n, field.text + caret, tail_n + 1);
    snprintf(field.text, (size_t)field.cap, "%s", rebuilt);
    *field.len = (int)strlen(field.text);
    *field.caret = (int)(head + common_n);
    if (*field.caret > *field.len) {
        *field.caret = *field.len;
    }
    return 1;
}
#endif

void ucad_file_scroll(UcadShell *shell, double dy)
{
    if (!shell || !shell->file_menu || dy == 0.0) {
        return;
    }
    if (dy > 0.0) {
        shell->file_scroll--;
    } else {
        shell->file_scroll++;
    }
    int count = ucad_file_choice_count(shell, shell->file_menu);
    if (shell->file_scroll > count - 1) {
        shell->file_scroll = count - 1;
    }
    if (shell->file_scroll < 0) {
        shell->file_scroll = 0;
    }
}

static void focus_field(UcadShell *shell, int kind)
{
    shell->file_menu = 0;
    shell->file_press = 0;
    shell->file_edit = kind;
    shell->command_open = 0;
}

void ucad_file_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit)
{
    (void)drawing;
    if (!shell || !hit) {
        return;
    }
    if (hit->part == UCAD_FILE_CHOICE) {
        ucad_file_apply_choice(shell, shell->file_menu, hit->value);
        return;
    }
    if (hit->part == UCAD_FILE_DISMISS) {
        shell->file_menu = 0;
        shell->file_edit = 0;
        shell->file_press = 0;
        return;
    }
    if (hit->part == UCAD_FILE_PROJECT) {
        shell->file_menu = 0;
        shell->file_press = 0;
        snprintf(shell->status, sizeof shell->status, "Project is not available yet");
        return;
    }
    if (hit->part == UCAD_FILE_FILE) {
        shell->file_open ^= UCAD_FILE_OPEN_FILE;
        shell->file_press = 0;
        if (!(shell->file_open & UCAD_FILE_OPEN_FILE)) {
            shell->file_menu = 0;
            shell->file_edit = 0;
        }
        return;
    }
    if (hit->part == UCAD_FILE_OPEN_BROWSE || hit->part == UCAD_FILE_SAVE_BROWSE) {
        shell->file_menu = 0;
        shell->file_press = hit->part;
        snprintf(shell->status, sizeof shell->status, "Browse is not available yet");
        return;
    }
    if (hit->part == UCAD_FILE_OPEN || hit->part == UCAD_FILE_SAVE || hit->part == UCAD_FILE_TAGS) {
        focus_field(shell, hit->part);
        return;
    }
    int menu = ucad_file_menu_for(hit->part);
    if (menu) {
        open_file_menu(shell, menu);
        return;
    }
    shell->file_menu = 0;
    shell->file_press = 0;
}

int ucad_file_input(UcadShell *shell, UcadDrawing *drawing, UcadView *view, UcadTuning *tune, float view_w, float view_h,
                    int key, unsigned text, int is_text)
{
    if (!shell) {
        return 0;
    }
    int editing = shell->file_edit == UCAD_FILE_OPEN || shell->file_edit == UCAD_FILE_SAVE ||
                  shell->file_edit == UCAD_FILE_TAGS;
    if (!editing) {
        if (!is_text && key == UCAD_KEY_ESCAPE && shell->file_menu) {
            shell->file_menu = 0;
            return shell->command_open ? 0 : 1;
        }
        return 0;
    }
    if (is_text) {
        if (text >= 32 && text < 127) {
            file_insert(shell, (char)text);
        }
        return 1;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->file_edit = 0;
        return 1;
    }
    if (key == UCAD_KEY_RETURN) {
        ucad_file_commit(shell, drawing, view, tune, view_w, view_h);
        return 1;
    }
    if (key == UCAD_KEY_TAB) {
#ifndef _WIN32
        if (shell->file_edit != UCAD_FILE_TAGS) {
            file_complete(shell);
        }
#endif
        return 1;
    }
    FileField field;
    if (!file_field(shell, &field)) {
        return 1;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (*field.caret > 0) {
            int caret = *field.caret;
            memmove(field.text + caret - 1, field.text + caret, (size_t)(*field.len - caret + 1));
            *field.caret = caret - 1;
            *field.len -= 1;
        }
        return 1;
    }
    if (key == UCAD_KEY_DELETE) {
        if (*field.caret >= 0 && *field.caret < *field.len) {
            memmove(field.text + *field.caret, field.text + *field.caret + 1, (size_t)(*field.len - *field.caret));
            *field.len -= 1;
        }
        return 1;
    }
    if (key == UCAD_KEY_LEFT && *field.caret > 0) {
        *field.caret -= 1;
        return 1;
    }
    if (key == UCAD_KEY_RIGHT && *field.caret < *field.len) {
        *field.caret += 1;
        return 1;
    }
    if (key == UCAD_KEY_UP) {
        *field.caret = 0;
        return 1;
    }
    if (key == UCAD_KEY_DOWN) {
        *field.caret = *field.len;
        return 1;
    }
    if (key == UCAD_KEY_SPACE) {
        file_insert(shell, ' ');
        return 1;
    }
    return 1;
}
