#include "ucad.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* JSON settings, version 1.
   ~/.ucad/global_settings.json (USERPROFILE on Windows) holds the window
   settings, the View status readouts, units, hatch, line, and dimensions, plus
   auth. A project <name>.uprj holds those same fields except auth, plus the
   project name, relative file names, and repository. Dimensions units and
   length type are both $LUNITS. The dimensions value is applied after the
   length type. A loaded project overlays the home file. Closing the project
   applies the home file again. */

#define CFG_PATH 1024
#define CFG_FILES 256
#define CFG_DEPTH 32

typedef struct Json {
    const char *p;
    const char *end;
    int depth;
} Json;

typedef struct ConfigValues {
    int has_grid, grid;
    int has_opacity, opacity;
    int has_lunits, lunits;
    int has_luprec, luprec;
    int has_aunits, aunits;
    int has_auprec, auprec;
    int has_insunits, insunits;
    int has_angbase;
    double angbase;
    int has_angdir, angdir;
    int has_lighting, lighting;
    int has_pattern;
    char pattern[32];
    int has_hscale;
    double hscale;
    int has_hangle;
    double hangle;
    int has_hbg, hbg;
    int has_htrans, htrans;
    int has_hassoc, hassoc;
    int has_hisland, hisland;
    int has_horder, horder;
    int has_hgap;
    double hgap;
    int has_dheight;
    double dheight;
    int has_darrow;
    double darrow;
    int has_dexo;
    double dexo;
    int has_dunits, dunits;
    int has_dlayer;
    char dlayer[256];
    int has_lcolor, lcolor;
    int has_lltype;
    char lltype[256];
    int has_lweight, lweight;
    int has_lscale;
    double lscale;
    int has_status[UCAD_STATUS_COUNT];
    int status_on[UCAD_STATUS_COUNT];
} ConfigValues;

typedef struct ParseOut {
    ConfigValues values;
    char **files;
    int file_count;
    int file_cap;
    char *repository;
    char *auth;
    int saw_version;
} ParseOut;

typedef struct EmitCtx {
    const UcadShell *shell;
    const UcadDrawing *drawing;
    const char *project_name;
    char **files;
    int file_count;
    const char *repository;
    const char *auth;
} EmitCtx;

static void say(char *status, size_t status_n, const char *text)
{
    if (!status || status_n == 0) {
        return;
    }
    snprintf(status, status_n, "%s", text);
}

static void skip_ws(Json *j)
{
    while (j->p < j->end) {
        char c = *j->p;
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        j->p++;
    }
}

static int consume(Json *j, char c)
{
    if (j->p < j->end && *j->p == c) {
        j->p++;
        return 1;
    }
    return 0;
}

static int hex_val(int c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static int emit_utf8(char *out, size_t out_n, size_t *used, unsigned code)
{
    char tmp[3];
    int len = 0;
    if (code < 0x80u) {
        tmp[0] = (char)code;
        len = 1;
    } else if (code < 0x800u) {
        tmp[0] = (char)(0xC0u | (code >> 6));
        tmp[1] = (char)(0x80u | (code & 0x3Fu));
        len = 2;
    } else if (code < 0x10000u) {
        tmp[0] = (char)(0xE0u | (code >> 12));
        tmp[1] = (char)(0x80u | ((code >> 6) & 0x3Fu));
        tmp[2] = (char)(0x80u | (code & 0x3Fu));
        len = 3;
    } else {
        return 0;
    }
    if (*used + (size_t)len >= out_n) {
        return 0;
    }
    memcpy(out + *used, tmp, (size_t)len);
    *used += (size_t)len;
    return 1;
}

/* 1 fits, -1 consumed but did not fit, 0 syntax error. */
static int parse_string(Json *j, char *out, size_t out_n)
{
    skip_ws(j);
    if (j->p >= j->end || *j->p != '"') {
        return 0;
    }
    j->p++;
    size_t used = 0;
    int overflow = 0;
    if (out && out_n > 0) {
        out[0] = 0;
    }
    while (j->p < j->end) {
        unsigned char c = (unsigned char)*j->p;
        if (c == '"') {
            j->p++;
            if (out && used < out_n) {
                out[used] = 0;
            }
            return overflow ? -1 : 1;
        }
        if (c < 0x20) {
            return 0;
        }
        j->p++;
        unsigned code = c;
        if (c == '\\') {
            if (j->p >= j->end) {
                return 0;
            }
            char esc = *j->p++;
            if (esc == '"' || esc == '\\' || esc == '/') {
                code = (unsigned char)esc;
            } else if (esc == 'b') {
                code = '\b';
            } else if (esc == 'f') {
                code = '\f';
            } else if (esc == 'n') {
                code = '\n';
            } else if (esc == 'r') {
                code = '\r';
            } else if (esc == 't') {
                code = '\t';
            } else if (esc == 'u') {
                unsigned u = 0;
                for (int i = 0; i < 4; i++) {
                    if (j->p >= j->end) {
                        return 0;
                    }
                    int h = hex_val((unsigned char)*j->p++);
                    if (h < 0) {
                        return 0;
                    }
                    u = (u << 4) | (unsigned)h;
                }
                if (u >= 0xD800u && u <= 0xDFFFu) {
                    return 0;
                }
                code = u;
            } else {
                return 0;
            }
        }
        if (!overflow) {
            if (code < 0x80u) {
                if (!out || used + 1 >= out_n) {
                    overflow = 1;
                } else {
                    out[used++] = (char)code;
                }
            } else if (!out || !emit_utf8(out, out_n, &used, code)) {
                overflow = 1;
            }
        }
    }
    return 0;
}

static int skip_string(Json *j)
{
    return parse_string(j, NULL, 0) != 0;
}

static int parse_number(Json *j, double *out)
{
    skip_ws(j);
    const char *start = j->p;
    if (j->p < j->end && *j->p == '-') {
        j->p++;
    }
    int digits = 0;
    while (j->p < j->end && isdigit((unsigned char)*j->p)) {
        j->p++;
        digits++;
    }
    if (j->p < j->end && *j->p == '.') {
        j->p++;
        while (j->p < j->end && isdigit((unsigned char)*j->p)) {
            j->p++;
            digits++;
        }
    }
    if (digits == 0) {
        return 0;
    }
    if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
        const char *exp = j->p;
        j->p++;
        if (j->p < j->end && (*j->p == '+' || *j->p == '-')) {
            j->p++;
        }
        int exp_digits = 0;
        while (j->p < j->end && isdigit((unsigned char)*j->p)) {
            j->p++;
            exp_digits++;
        }
        if (exp_digits == 0) {
            j->p = exp;
        }
    }
    size_t n = (size_t)(j->p - start);
    if (n == 0 || n >= 128) {
        return 0;
    }
    char buf[128];
    memcpy(buf, start, n);
    buf[n] = 0;
    char *end = NULL;
    double value = strtod(buf, &end);
    if (end == buf || *end || !isfinite(value)) {
        return 0;
    }
    *out = value;
    return 1;
}

static int as_int(double value, int *out)
{
    if (!isfinite(value) || value < -2147483648.0 || value > 2147483647.0) {
        return 0;
    }
    int n = (int)value;
    if ((double)n != value) {
        return 0;
    }
    *out = n;
    return 1;
}

static int ident_char(int c)
{
    return isalnum(c) || c == '_';
}

static int parse_bool(Json *j, int *out)
{
    skip_ws(j);
    size_t left = (size_t)(j->end - j->p);
    if (left >= 4 && memcmp(j->p, "true", 4) == 0 && (left == 4 || !ident_char((unsigned char)j->p[4]))) {
        j->p += 4;
        *out = 1;
        return 1;
    }
    if (left >= 5 && memcmp(j->p, "false", 5) == 0 && (left == 5 || !ident_char((unsigned char)j->p[5]))) {
        j->p += 5;
        *out = 0;
        return 1;
    }
    return 0;
}

static int skip_literal(Json *j, const char *word)
{
    skip_ws(j);
    size_t n = strlen(word);
    size_t left = (size_t)(j->end - j->p);
    if (left < n || memcmp(j->p, word, n) != 0) {
        return 0;
    }
    if (left > n && ident_char((unsigned char)j->p[n])) {
        return 0;
    }
    j->p += n;
    return 1;
}

static int skip_value(Json *j);

static int skip_object(Json *j)
{
    if (j->depth >= CFG_DEPTH) {
        return 0;
    }
    j->depth++;
    skip_ws(j);
    if (!consume(j, '{')) {
        j->depth--;
        return 0;
    }
    skip_ws(j);
    if (consume(j, '}')) {
        j->depth--;
        return 1;
    }
    for (;;) {
        if (!skip_string(j)) {
            j->depth--;
            return 0;
        }
        skip_ws(j);
        if (!consume(j, ':')) {
            j->depth--;
            return 0;
        }
        if (!skip_value(j)) {
            j->depth--;
            return 0;
        }
        skip_ws(j);
        if (consume(j, ',')) {
            skip_ws(j);
            continue;
        }
        int ok = consume(j, '}');
        j->depth--;
        return ok;
    }
}

static int skip_array(Json *j)
{
    if (j->depth >= CFG_DEPTH) {
        return 0;
    }
    j->depth++;
    skip_ws(j);
    if (!consume(j, '[')) {
        j->depth--;
        return 0;
    }
    skip_ws(j);
    if (consume(j, ']')) {
        j->depth--;
        return 1;
    }
    for (;;) {
        if (!skip_value(j)) {
            j->depth--;
            return 0;
        }
        skip_ws(j);
        if (consume(j, ',')) {
            skip_ws(j);
            continue;
        }
        int ok = consume(j, ']');
        j->depth--;
        return ok;
    }
}

static int skip_value(Json *j)
{
    skip_ws(j);
    if (j->p >= j->end) {
        return 0;
    }
    char c = *j->p;
    if (c == '"') {
        return skip_string(j);
    }
    if (c == '{') {
        return skip_object(j);
    }
    if (c == '[') {
        return skip_array(j);
    }
    if (c == 't') {
        return skip_literal(j, "true");
    }
    if (c == 'f') {
        return skip_literal(j, "false");
    }
    if (c == 'n') {
        return skip_literal(j, "null");
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        double ignored = 0.0;
        return parse_number(j, &ignored);
    }
    return 0;
}

static void free_files(ParseOut *out)
{
    for (int i = 0; i < out->file_count; i++) {
        free(out->files[i]);
    }
    free(out->files);
    out->files = NULL;
    out->file_count = 0;
    out->file_cap = 0;
}

static void free_parse(ParseOut *out)
{
    if (!out) {
        return;
    }
    free_files(out);
    free(out->repository);
    free(out->auth);
    out->repository = NULL;
    out->auth = NULL;
}

static int add_file(ParseOut *out, const char *path)
{
    if (out->file_count >= CFG_FILES) {
        return 0;
    }
    if (out->file_count == out->file_cap) {
        int cap = out->file_cap > 0 ? out->file_cap * 2 : 8;
        if (cap > CFG_FILES) {
            cap = CFG_FILES;
        }
        char **next = (char **)realloc(out->files, (size_t)cap * sizeof(*next));
        if (!next) {
            return 0;
        }
        out->files = next;
        out->file_cap = cap;
    }
    size_t n = strlen(path);
    char *copy = (char *)malloc(n + 1);
    if (!copy) {
        return 0;
    }
    memcpy(copy, path, n + 1);
    out->files[out->file_count++] = copy;
    return 1;
}

static int parse_files(Json *j, ParseOut *out)
{
    skip_ws(j);
    if (!consume(j, '[')) {
        return 0;
    }
    free_files(out);
    skip_ws(j);
    if (consume(j, ']')) {
        return 1;
    }
    for (;;) {
        char path[512];
        int got = parse_string(j, path, sizeof path);
        if (got != 1) {
            return 0;
        }
        if (!add_file(out, path)) {
            return 0;
        }
        skip_ws(j);
        if (consume(j, ',')) {
            skip_ws(j);
            continue;
        }
        return consume(j, ']');
    }
}

static int take_raw_object(Json *j, char **dest)
{
    skip_ws(j);
    const char *start = j->p;
    if (j->p >= j->end || *j->p != '{') {
        return 0;
    }
    if (!skip_value(j)) {
        return 0;
    }
    size_t n = (size_t)(j->p - start);
    char *copy = (char *)malloc(n + 1);
    if (!copy) {
        return 0;
    }
    memcpy(copy, start, n);
    copy[n] = 0;
    free(*dest);
    *dest = copy;
    return 1;
}

static int take_int(Json *j, int *has, int *dest, int lo, int hi)
{
    skip_ws(j);
    if (j->p < j->end && (*j->p == '-' || isdigit((unsigned char)*j->p))) {
        double value = 0.0;
        int n = 0;
        if (!parse_number(j, &value)) {
            return 0;
        }
        if (has && dest && as_int(value, &n) && n >= lo && n <= hi) {
            *has = 1;
            *dest = n;
        }
        return 1;
    }
    return skip_value(j);
}

static int take_real(Json *j, int *has, double *dest)
{
    skip_ws(j);
    if (j->p < j->end && (*j->p == '-' || isdigit((unsigned char)*j->p))) {
        double value = 0.0;
        if (!parse_number(j, &value)) {
            return 0;
        }
        if (has && dest) {
            *has = 1;
            *dest = value;
        }
        return 1;
    }
    return skip_value(j);
}

static int take_bool(Json *j, int *has, int *dest)
{
    int bit = 0;
    if (parse_bool(j, &bit)) {
        if (has && dest) {
            *has = 1;
            *dest = bit;
        }
        return 1;
    }
    return skip_value(j);
}

static int take_text(Json *j, int *has, char *dest, size_t dest_n)
{
    skip_ws(j);
    if (j->p < j->end && *j->p == '"') {
        int got = parse_string(j, dest, dest_n);
        if (got == 0) {
            return 0;
        }
        if (got == 1 && has) {
            *has = 1;
        }
        return 1;
    }
    return skip_value(j);
}

static const char *k_status_key[] = {
    "units",
    "xy_location",
    "zoom_percentage",
    "snap_status",
    "graphics_api",
    "fps",
};

_Static_assert(sizeof k_status_key / sizeof k_status_key[0] == UCAD_STATUS_COUNT, "status settings keys");

static int on_status(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        if (strcmp(key, k_status_key[i]) == 0) {
            return take_bool(j, &v->has_status[i], &v->status_on[i]);
        }
    }
    return skip_value(j);
}

static int on_settings(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "grid_intensity") == 0) {
        return take_int(j, &v->has_grid, &v->grid, 0, 100);
    }
    if (strcmp(key, "dropdown_transparency") == 0) {
        return take_int(j, &v->has_opacity, &v->opacity, 0, 100);
    }
    return skip_value(j);
}

static int on_units(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "length_type") == 0) {
        return take_int(j, &v->has_lunits, &v->lunits, 1, 5);
    }
    if (strcmp(key, "length_precision") == 0) {
        return take_int(j, &v->has_luprec, &v->luprec, 0, 8);
    }
    if (strcmp(key, "angle_type") == 0) {
        return take_int(j, &v->has_aunits, &v->aunits, 0, 4);
    }
    if (strcmp(key, "angle_precision") == 0) {
        return take_int(j, &v->has_auprec, &v->auprec, 0, 8);
    }
    if (strcmp(key, "insertion_scale") == 0) {
        return take_int(j, &v->has_insunits, &v->insunits, 0, 21);
    }
    if (strcmp(key, "base_angle") == 0) {
        return take_real(j, &v->has_angbase, &v->angbase);
    }
    if (strcmp(key, "angle_direction") == 0) {
        return take_int(j, &v->has_angdir, &v->angdir, 0, 1);
    }
    if (strcmp(key, "lighting") == 0) {
        return take_int(j, &v->has_lighting, &v->lighting, 0, 2);
    }
    return skip_value(j);
}

static int on_hatch(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "pattern") == 0) {
        return take_text(j, &v->has_pattern, v->pattern, sizeof v->pattern);
    }
    if (strcmp(key, "scale") == 0) {
        return take_real(j, &v->has_hscale, &v->hscale);
    }
    if (strcmp(key, "angle") == 0) {
        return take_real(j, &v->has_hangle, &v->hangle);
    }
    if (strcmp(key, "alt_color") == 0) {
        return take_int(j, &v->has_hbg, &v->hbg, -1, 255);
    }
    if (strcmp(key, "transparency") == 0) {
        return take_int(j, &v->has_htrans, &v->htrans, 0, 90);
    }
    if (strcmp(key, "associative") == 0) {
        return take_bool(j, &v->has_hassoc, &v->hassoc);
    }
    if (strcmp(key, "island") == 0) {
        return take_bool(j, &v->has_hisland, &v->hisland);
    }
    if (strcmp(key, "draw_order") == 0) {
        return take_int(j, &v->has_horder, &v->horder, 0, 4);
    }
    if (strcmp(key, "gap") == 0) {
        return take_real(j, &v->has_hgap, &v->hgap);
    }
    return skip_value(j);
}

static int on_line(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "color") == 0) {
        return take_int(j, &v->has_lcolor, &v->lcolor, 0, 256);
    }
    if (strcmp(key, "linetype") == 0) {
        return take_text(j, &v->has_lltype, v->lltype, sizeof v->lltype);
    }
    if (strcmp(key, "lineweight") == 0) {
        return take_int(j, &v->has_lweight, &v->lweight, -3, 211);
    }
    if (strcmp(key, "linetype_scale") == 0) {
        return take_real(j, &v->has_lscale, &v->lscale);
    }
    return skip_value(j);
}

static int on_dimensions(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    ConfigValues *v = &out->values;
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "text_height") == 0) {
        return take_real(j, &v->has_dheight, &v->dheight);
    }
    if (strcmp(key, "arrow_size") == 0) {
        return take_real(j, &v->has_darrow, &v->darrow);
    }
    if (strcmp(key, "extension_offset") == 0) {
        return take_real(j, &v->has_dexo, &v->dexo);
    }
    if (strcmp(key, "units") == 0) {
        return take_int(j, &v->has_dunits, &v->dunits, 1, 5);
    }
    if (strcmp(key, "layer") == 0) {
        return take_text(j, &v->has_dlayer, v->dlayer, sizeof v->dlayer);
    }
    return skip_value(j);
}

static int parse_section(Json *j, ParseOut *out, int (*on_key)(Json *, ParseOut *))
{
    if (j->depth >= CFG_DEPTH) {
        return 0;
    }
    j->depth++;
    skip_ws(j);
    if (!consume(j, '{')) {
        j->depth--;
        return 0;
    }
    skip_ws(j);
    if (consume(j, '}')) {
        j->depth--;
        return 1;
    }
    for (;;) {
        if (!on_key(j, out)) {
            j->depth--;
            return 0;
        }
        skip_ws(j);
        if (consume(j, ',')) {
            skip_ws(j);
            continue;
        }
        int ok = consume(j, '}');
        j->depth--;
        return ok;
    }
}

static int on_project(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "files") == 0) {
        return parse_files(j, out);
    }
    if (strcmp(key, "repository") == 0) {
        skip_ws(j);
        if (j->p < j->end && *j->p == '{') {
            return take_raw_object(j, &out->repository);
        }
        return skip_value(j);
    }
    return skip_value(j);
}

static int on_top(Json *j, ParseOut *out)
{
    char key[64];
    int got = parse_string(j, key, sizeof key);
    if (got == 0) {
        return 0;
    }
    skip_ws(j);
    if (!consume(j, ':')) {
        return 0;
    }
    if (got < 0) {
        return skip_value(j);
    }
    if (strcmp(key, "version") == 0) {
        double value = 0.0;
        int n = 0;
        if (!parse_number(j, &value) || !as_int(value, &n) || n != 1) {
            return 0;
        }
        out->saw_version = 1;
        return 1;
    }
    if (strcmp(key, "settings") == 0) {
        return parse_section(j, out, on_settings);
    }
    if (strcmp(key, "status") == 0) {
        return parse_section(j, out, on_status);
    }
    if (strcmp(key, "units") == 0) {
        return parse_section(j, out, on_units);
    }
    if (strcmp(key, "hatch") == 0) {
        return parse_section(j, out, on_hatch);
    }
    if (strcmp(key, "line") == 0) {
        return parse_section(j, out, on_line);
    }
    if (strcmp(key, "dimensions") == 0) {
        return parse_section(j, out, on_dimensions);
    }
    if (strcmp(key, "project") == 0) {
        return parse_section(j, out, on_project);
    }
    if (strcmp(key, "auth") == 0) {
        skip_ws(j);
        if (j->p < j->end && *j->p == '{') {
            return take_raw_object(j, &out->auth);
        }
        return skip_value(j);
    }
    return skip_value(j);
}

static int parse_document(const char *text, ParseOut *out)
{
    Json j;
    j.p = text ? text : "";
    j.end = j.p + strlen(j.p);
    j.depth = 0;
    if (!parse_section(&j, out, on_top)) {
        free_parse(out);
        return 0;
    }
    skip_ws(&j);
    if (j.p != j.end || !out->saw_version) {
        free_parse(out);
        return 0;
    }
    return 1;
}

static void apply_values(UcadShell *shell, UcadDrawing *drawing, const ConfigValues *v, int apply_drawing)
{
    if (shell) {
        if (v->has_grid) {
            shell->grid_intensity = v->grid;
        }
        if (v->has_opacity) {
            shell->menu_opacity = v->opacity;
        }
        for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
            if (v->has_status[i]) {
                shell->status_show[i] = v->status_on[i] ? 1 : 0;
            }
        }
    }
    if (!drawing || !apply_drawing) {
        return;
    }
    int was = drawing->modified;
    if (v->has_lunits) {
        ucad_units_set_lunits(drawing, v->lunits);
    }
    if (v->has_luprec) {
        ucad_units_set_luprec(drawing, v->luprec);
    }
    if (v->has_aunits) {
        ucad_units_set_aunits(drawing, v->aunits);
    }
    if (v->has_auprec) {
        ucad_units_set_auprec(drawing, v->auprec);
    }
    if (v->has_insunits) {
        ucad_units_set_insunits(drawing, v->insunits);
    }
    if (v->has_angbase) {
        drawing->angbase = v->angbase;
    }
    if (v->has_angdir) {
        ucad_units_set_angdir(drawing, v->angdir);
    }
    if (v->has_lighting) {
        ucad_units_set_lighting(drawing, v->lighting);
    }
    if (v->has_pattern) {
        ucad_hatch_set_pattern(drawing, v->pattern);
    }
    if (v->has_hscale) {
        ucad_hatch_set_scale(drawing, v->hscale);
    }
    if (v->has_hangle) {
        ucad_hatch_set_angle(drawing, v->hangle);
    }
    if (v->has_hbg && (v->hbg == -1 || (v->hbg >= 1 && v->hbg <= 255))) {
        ucad_hatch_set_bg(drawing, v->hbg);
    }
    if (v->has_htrans) {
        ucad_hatch_set_trans(drawing, v->htrans);
    }
    if (v->has_hassoc) {
        ucad_hatch_set_assoc(drawing, v->hassoc);
    }
    if (v->has_hisland) {
        ucad_hatch_set_island(drawing, v->hisland);
    }
    if (v->has_horder) {
        ucad_hatch_set_order(drawing, v->horder);
    }
    if (v->has_hgap) {
        ucad_hatch_set_gap(drawing, v->hgap);
    }
    if (v->has_lcolor) {
        ucad_line_set_color(drawing, v->lcolor);
    }
    if (v->has_lltype) {
        ucad_line_set_ltype_name(drawing, v->lltype);
    }
    if (v->has_lweight) {
        ucad_line_set_weight(drawing, v->lweight);
    }
    if (v->has_lscale && isfinite(v->lscale) && v->lscale > 0.0) {
        ucad_line_set_ltscale(drawing, v->lscale);
    }
    if (v->has_dheight) {
        ucad_dim_set_height(drawing, v->dheight);
    }
    if (v->has_darrow) {
        ucad_dim_set_arrow(drawing, v->darrow);
    }
    if (v->has_dexo) {
        ucad_dim_set_exo(drawing, v->dexo);
    }
    if (v->has_dunits) {
        ucad_units_set_lunits(drawing, v->dunits);
    }
    if (v->has_dlayer) {
        ucad_dim_set_layer(drawing, v->dlayer);
    }
    drawing->modified = was;
}

static char *read_all(const char *path, int *missing)
{
    if (missing) {
        *missing = 0;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (missing && errno == ENOENT) {
            *missing = 1;
        }
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0 || sz > 1024 * 1024) {
        fclose(fp);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[sz] = 0;
    return buf;
}

static int pfmt(FILE *fp, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(fp, fmt, ap);
    va_end(ap);
    return n >= 0;
}

static int emit_string(FILE *fp, const char *text)
{
    if (fputc('"', fp) == EOF) {
        return 0;
    }
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    for (; *p; p++) {
        if (*p == '"' || *p == '\\') {
            if (!pfmt(fp, "\\%c", *p)) {
                return 0;
            }
        } else if (*p == '\n') {
            if (fputs("\\n", fp) == EOF) {
                return 0;
            }
        } else if (*p == '\r') {
            if (fputs("\\r", fp) == EOF) {
                return 0;
            }
        } else if (*p == '\t') {
            if (fputs("\\t", fp) == EOF) {
                return 0;
            }
        } else if (*p < 0x20) {
            if (!pfmt(fp, "\\u%04x", *p)) {
                return 0;
            }
        } else if (fputc(*p, fp) == EOF) {
            return 0;
        }
    }
    return fputc('"', fp) != EOF;
}

static void line_type_label(const UcadDrawing *drawing, char *out, size_t out_n)
{
    const char *name = "ByLayer";
    int ltype = drawing ? drawing->line_ltype : -1;
    if (ltype == -2) {
        name = "ByBlock";
    } else if (ltype == -3) {
        name = "Continuous";
    } else if (drawing && ltype >= 0 && drawing->ltypes && ltype < drawing->ltype_count &&
               drawing->ltypes[ltype].name[0]) {
        name = drawing->ltypes[ltype].name;
    }
    snprintf(out, out_n, "%s", name);
}

static int emit_real(FILE *fp, const char *indent, const char *key, double value, int comma)
{
    double shown = isfinite(value) ? value : 0.0;
    return pfmt(fp, "%s\"%s\": %.17g%s\n", indent, key, shown, comma ? "," : "");
}

static int emit_sections(FILE *fp, const EmitCtx *ctx)
{
    const UcadShell *shell = ctx->shell;
    const UcadDrawing *drawing = ctx->drawing;
    if (!pfmt(fp, "  \"settings\": {\n") ||
        !pfmt(fp, "    \"grid_intensity\": %d,\n", shell->grid_intensity) ||
        !pfmt(fp, "    \"dropdown_transparency\": %d\n", shell->menu_opacity) ||
        !pfmt(fp, "  },\n") || !pfmt(fp, "  \"units\": {\n") ||
        !pfmt(fp, "    \"length_type\": %d,\n", drawing->lunits) ||
        !pfmt(fp, "    \"length_precision\": %d,\n", drawing->luprec) ||
        !pfmt(fp, "    \"angle_type\": %d,\n", drawing->aunits) ||
        !pfmt(fp, "    \"angle_precision\": %d,\n", drawing->auprec) ||
        !pfmt(fp, "    \"insertion_scale\": %d,\n", drawing->insunits)) {
        return 0;
    }
    if (!emit_real(fp, "    ", "base_angle", drawing->angbase, 1) ||
        !pfmt(fp, "    \"angle_direction\": %d,\n", drawing->angdir ? 1 : 0) ||
        !pfmt(fp, "    \"lighting\": %d\n", drawing->lightingunits) || !pfmt(fp, "  },\n") ||
        !pfmt(fp, "  \"hatch\": {\n") || !pfmt(fp, "    \"pattern\": ") ||
        !emit_string(fp, drawing->hatch_pattern) || !pfmt(fp, ",\n")) {
        return 0;
    }
    if (!emit_real(fp, "    ", "scale", drawing->hatch_scale, 1) ||
        !emit_real(fp, "    ", "angle", drawing->hatch_angle, 1) ||
        !pfmt(fp, "    \"alt_color\": %d,\n", drawing->hatch_bg) ||
        !pfmt(fp, "    \"transparency\": %d,\n", drawing->hatch_trans) ||
        !pfmt(fp, "    \"associative\": %s,\n", drawing->hatch_assoc ? "true" : "false") ||
        !pfmt(fp, "    \"island\": %s,\n", drawing->hatch_island ? "true" : "false") ||
        !pfmt(fp, "    \"draw_order\": %d,\n", drawing->hatch_order)) {
        return 0;
    }
    char lname[256];
    line_type_label(drawing, lname, sizeof lname);
    if (!emit_real(fp, "    ", "gap", drawing->hatch_gap, 0) || !pfmt(fp, "  },\n") ||
        !pfmt(fp, "  \"line\": {\n") || !pfmt(fp, "    \"color\": %d,\n", drawing->line_color) ||
        !pfmt(fp, "    \"linetype\": ") || !emit_string(fp, lname) || !pfmt(fp, ",\n") ||
        !pfmt(fp, "    \"lineweight\": %d,\n", drawing->line_weight)) {
        return 0;
    }
    if (!emit_real(fp, "    ", "linetype_scale", drawing->line_ltscale, 0) || !pfmt(fp, "  },\n") ||
        !pfmt(fp, "  \"dimensions\": {\n")) {
        return 0;
    }
    if (!emit_real(fp, "    ", "text_height", drawing->dim_height, 1) ||
        !emit_real(fp, "    ", "arrow_size", drawing->dim_arrow, 1) ||
        !emit_real(fp, "    ", "extension_offset", drawing->dim_exo, 1) ||
        !pfmt(fp, "    \"units\": %d,\n", drawing->lunits) || !pfmt(fp, "    \"layer\": ") ||
        !emit_string(fp, drawing->dimlayer)) {
        return 0;
    }
    if (!pfmt(fp, "\n  },\n") || !pfmt(fp, "  \"status\": {\n")) {
        return 0;
    }
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        if (!pfmt(fp, "    \"%s\": %s%s\n", k_status_key[i], shell->status_show[i] ? "true" : "false",
                  i + 1 < UCAD_STATUS_COUNT ? "," : "")) {
            return 0;
        }
    }
    return pfmt(fp, "  }");
}

static int emit_document(FILE *fp, void *vctx)
{
    const EmitCtx *ctx = (const EmitCtx *)vctx;
    if (!pfmt(fp, "{\n  \"version\": 1,\n")) {
        return 0;
    }
    if (ctx->project_name) {
        if (!pfmt(fp, "  \"project\": {\n    \"name\": ") || !emit_string(fp, ctx->project_name) ||
            !pfmt(fp, ",\n    \"files\": ")) {
            return 0;
        }
        if (ctx->file_count <= 0) {
            if (!pfmt(fp, "[],\n")) {
                return 0;
            }
        } else {
            if (!pfmt(fp, "[\n")) {
                return 0;
            }
            for (int i = 0; i < ctx->file_count; i++) {
                if (!pfmt(fp, "      ") || !emit_string(fp, ctx->files[i])) {
                    return 0;
                }
                if (!pfmt(fp, "%s\n", i + 1 < ctx->file_count ? "," : "")) {
                    return 0;
                }
            }
            if (!pfmt(fp, "    ],\n")) {
                return 0;
            }
        }
        if (ctx->repository && ctx->repository[0]) {
            if (!pfmt(fp, "    \"repository\": %s\n", ctx->repository)) {
                return 0;
            }
        } else if (!pfmt(fp, "    \"repository\": {}\n")) {
            return 0;
        }
        if (!pfmt(fp, "  },\n")) {
            return 0;
        }
    }
    if (!emit_sections(fp, ctx)) {
        return 0;
    }
    if (ctx->project_name) {
        return pfmt(fp, "\n}\n");
    }
    if (ctx->auth && ctx->auth[0]) {
        return pfmt(fp, ",\n  \"auth\": %s\n}\n", ctx->auth);
    }
    return pfmt(fp, ",\n  \"auth\": {}\n}\n");
}

static int tighten(FILE *fp, int mode)
{
#ifndef _WIN32
    int fd = fileno(fp);
    if (fd < 0 || fchmod(fd, (mode_t)mode) != 0) {
        return 0;
    }
#else
    (void)fp;
    (void)mode;
#endif
    return 1;
}

static int replace_file(const char *tmp, const char *path)
{
#ifdef _WIN32
    return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 1 : 0;
#else
    return rename(tmp, path) == 0;
#endif
}

static int write_json(const char *path, int mode, int (*emit)(FILE *, void *), void *ctx, char *status,
                      size_t status_n)
{
    char tmp[CFG_PATH + 8];
    int wrote = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (wrote < 0 || (size_t)wrote >= sizeof tmp) {
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    FILE *fp = fopen(tmp, "wb");
    if (!fp) {
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    int ok = tighten(fp, mode) && emit(fp, ctx);
    if (fclose(fp) != 0) {
        ok = 0;
    }
    if (!ok || !replace_file(tmp, path)) {
        remove(tmp);
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    return 1;
}

static int home_dir(char *out, size_t out_n)
{
    const char *home = getenv("HOME");
#ifdef _WIN32
    if (!home || !home[0]) {
        home = getenv("USERPROFILE");
    }
#endif
    if (!home || !home[0] || out_n == 0) {
        return 0;
    }
    int wrote = snprintf(out, out_n, "%s", home);
    return wrote > 0 && (size_t)wrote < out_n;
}

static int global_path(char *out, size_t out_n)
{
    char home[CFG_PATH];
    if (!home_dir(home, sizeof home)) {
        return 0;
    }
    int wrote = snprintf(out, out_n, "%s/.ucad/global_settings.json", home);
    return wrote > 0 && (size_t)wrote < out_n;
}

static int ensure_dir(const char *path)
{
    if (!path || !path[0]) {
        return 0;
    }
#ifdef _WIN32
    if (_mkdir(path) == 0) {
        return 1;
    }
    if (errno != EEXIST) {
        return 0;
    }
    struct _stat st;
    return _stat(path, &st) == 0 && (st.st_mode & _S_IFDIR) != 0;
#else
    if (mkdir(path, 0700) == 0) {
        return 1;
    }
    if (errno != EEXIST) {
        return 0;
    }
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static int is_sep(char c)
{
    return c == '/' || c == '\\';
}

static int path_absolute(const char *path)
{
    if (!path || !path[0]) {
        return 0;
    }
    if (is_sep(path[0])) {
        return 1;
    }
#ifdef _WIN32
    if (isalpha((unsigned char)path[0]) && path[1] == ':') {
        return 1;
    }
#endif
    return 0;
}

static int normalize_path(const char *path, char *out, size_t out_n)
{
    char joined[CFG_PATH];
    if (!path || !path[0] || out_n == 0) {
        return 0;
    }
    if (path_absolute(path)) {
        int wrote = snprintf(joined, sizeof joined, "%s", path);
        if (wrote < 0 || (size_t)wrote >= sizeof joined) {
            return 0;
        }
    } else {
        char cwd[CFG_PATH];
#ifdef _WIN32
        if (!_getcwd(cwd, (int)sizeof cwd)) {
            return 0;
        }
#else
        if (!getcwd(cwd, sizeof cwd)) {
            return 0;
        }
#endif
        size_t clen = strlen(cwd);
        int wrote = (clen > 0 && !is_sep(cwd[clen - 1]))
                        ? snprintf(joined, sizeof joined, "%s/%s", cwd, path)
                        : snprintf(joined, sizeof joined, "%s%s", cwd, path);
        if (wrote < 0 || (size_t)wrote >= sizeof joined) {
            return 0;
        }
    }
    char storage[CFG_PATH];
    int copied = snprintf(storage, sizeof storage, "%s", joined);
    if (copied < 0 || (size_t)copied >= sizeof storage) {
        return 0;
    }
    for (char *p = storage; *p; p++) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    char drive[4];
    drive[0] = 0;
    char *scan = storage;
    int absolute = scan[0] == '/';
#ifdef _WIN32
    if (isalpha((unsigned char)scan[0]) && scan[1] == ':') {
        drive[0] = scan[0];
        drive[1] = ':';
        drive[2] = 0;
        scan += 2;
        absolute = 1;
    }
#endif
    if (scan[0] == '/') {
        scan++;
    }
    char *parts[64];
    int count = 0;
    while (*scan) {
        char *start = scan;
        while (*scan && *scan != '/') {
            scan++;
        }
        size_t len = (size_t)(scan - start);
        if (*scan == '/') {
            *scan++ = 0;
        }
        if (len == 0 || (len == 1 && start[0] == '.')) {
            continue;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (count > 0) {
                count--;
            }
            continue;
        }
        if (count >= 64) {
            return 0;
        }
        parts[count++] = start;
    }
    size_t used = 0;
    if (drive[0]) {
        int wrote = snprintf(out, out_n, "%s", drive);
        if (wrote < 0 || (size_t)wrote >= out_n) {
            return 0;
        }
        used = (size_t)wrote;
    }
    if (absolute) {
        if (used + 1 >= out_n) {
            return 0;
        }
        out[used++] = '/';
        out[used] = 0;
    }
    if (count == 0) {
        if (!absolute && !drive[0]) {
            if (out_n < 2) {
                return 0;
            }
            out[0] = '.';
            out[1] = 0;
        }
        return 1;
    }
    for (int i = 0; i < count; i++) {
        int need_slash = !(used > 0 && out[used - 1] == '/');
        int wrote = need_slash ? snprintf(out + used, out_n - used, "/%s", parts[i])
                               : snprintf(out + used, out_n - used, "%s", parts[i]);
        if (wrote < 0 || (size_t)wrote >= out_n - used) {
            return 0;
        }
        used += (size_t)wrote;
    }
    return 1;
}

static int dirname_of(const char *path, char *out, size_t out_n)
{
    const char *slash = NULL;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') {
            slash = p;
        }
    }
    if (!slash) {
        return snprintf(out, out_n, ".") > 0 && out_n > 1;
    }
    if (slash == path) {
        return snprintf(out, out_n, "/") > 0 && (size_t)1 < out_n;
    }
#ifdef _WIN32
    if (slash == path + 2 && path[1] == ':') {
        int wrote = snprintf(out, out_n, "%c:/", path[0]);
        return wrote > 0 && (size_t)wrote < out_n;
    }
#endif
    size_t len = (size_t)(slash - path);
    if (len == 0 || len >= out_n) {
        return 0;
    }
    memcpy(out, path, len);
    out[len] = 0;
    return 1;
}

static const char *basename_of(const char *path)
{
    const char *base = path ? path : "";
    for (const char *p = base; *p; p++) {
        if (is_sep(*p)) {
            base = p + 1;
        }
    }
    return base;
}

static int is_uprj_name(const char *name)
{
    size_t n = strlen(name);
    if (n < 6) {
        return 0;
    }
    const unsigned char *e = (const unsigned char *)name + n - 5;
    return tolower(e[0]) == '.' && tolower(e[1]) == 'u' && tolower(e[2]) == 'p' && tolower(e[3]) == 'r' &&
           tolower(e[4]) == 'j';
}

static int is_regular(const char *path)
{
#ifdef _WIN32
    struct _stat st;
    return _stat(path, &st) == 0 && (st.st_mode & _S_IFREG) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

/* 1 found, 0 none, -1 the directory could not be read. */
static int find_uprj(const char *dir, char *path_out, size_t path_n, char *stem_out, size_t stem_n)
{
    char best[256];
    best[0] = 0;
#ifdef _WIN32
    char pattern[CFG_PATH];
    int wrote = snprintf(pattern, sizeof pattern, "%s/*", dir);
    if (wrote < 0 || (size_t)wrote >= sizeof pattern) {
        return -1;
    }
    WIN32_FIND_DATAA data;
    HANDLE handle = FindFirstFileA(pattern, &data);
    if (handle == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            continue;
        }
        if (!is_uprj_name(data.cFileName) || strlen(data.cFileName) >= sizeof best) {
            continue;
        }
        char full[CFG_PATH];
        int full_n = snprintf(full, sizeof full, "%s/%s", dir, data.cFileName);
        if (full_n < 0 || (size_t)full_n >= sizeof full || !is_regular(full)) {
            continue;
        }
        if (!best[0] || strcmp(data.cFileName, best) < 0) {
            snprintf(best, sizeof best, "%s", data.cFileName);
        }
    } while (FindNextFileA(handle, &data));
    FindClose(handle);
#else
    DIR *dp = opendir(dir);
    if (!dp) {
        return errno == ENOENT ? 0 : -1;
    }
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (!is_uprj_name(ent->d_name) || strlen(ent->d_name) >= sizeof best) {
            continue;
        }
        char full[CFG_PATH];
        int full_n = snprintf(full, sizeof full, "%s/%s", dir, ent->d_name);
        if (full_n < 0 || (size_t)full_n >= sizeof full || !is_regular(full)) {
            continue;
        }
        if (!best[0] || strcmp(ent->d_name, best) < 0) {
            snprintf(best, sizeof best, "%s", ent->d_name);
        }
    }
    closedir(dp);
#endif
    if (!best[0]) {
        return 0;
    }
    size_t name_n = strlen(best);
    if (name_n < 6 || name_n - 5 >= stem_n) {
        return -1;
    }
    int path_wrote = snprintf(path_out, path_n, "%s/%s", dir, best);
    if (path_wrote < 0 || (size_t)path_wrote >= path_n) {
        return -1;
    }
    memcpy(stem_out, best, name_n - 5);
    stem_out[name_n - 5] = 0;
    return 1;
}

static int project_dir(const UcadDrawing *drawing, char *out, size_t out_n)
{
    if (drawing->path[0]) {
        char abs_path[CFG_PATH];
        if (!normalize_path(drawing->path, abs_path, sizeof abs_path)) {
            return 0;
        }
        return dirname_of(abs_path, out, out_n);
    }
    char cwd[CFG_PATH];
#ifdef _WIN32
    if (!_getcwd(cwd, (int)sizeof cwd)) {
        return 0;
    }
#else
    if (!getcwd(cwd, sizeof cwd)) {
        return 0;
    }
#endif
    return normalize_path(cwd, out, out_n);
}

static int remember_drawing(ParseOut *out, const UcadDrawing *drawing)
{
    if (!drawing->path[0]) {
        return 1;
    }
    const char *base = basename_of(drawing->path);
    if (!base[0] || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
        return 1;
    }
    if (strlen(base) >= 512) {
        return 0;
    }
    for (int i = 0; i < out->file_count; i++) {
        if (strcmp(out->files[i], base) == 0) {
            return 1;
        }
    }
    return add_file(out, base);
}

int ucad_config_load(UcadShell *shell, UcadDrawing *drawing, const char *path, int apply_drawing)
{
    char owned[CFG_PATH];
    const char *use = path;
    if (!use) {
        if (!global_path(owned, sizeof owned)) {
            return 0;
        }
        use = owned;
    }
    int missing = 0;
    char *text = read_all(use, &missing);
    if (!text) {
        return missing ? 0 : -1;
    }
    ParseOut parsed;
    memset(&parsed, 0, sizeof parsed);
    int ok = parse_document(text, &parsed);
    free(text);
    if (!ok) {
        free_parse(&parsed);
        return -1;
    }
    apply_values(shell, drawing, &parsed.values, apply_drawing);
    free_parse(&parsed);
    return 1;
}

int ucad_config_save_global(const UcadShell *shell, const UcadDrawing *drawing, const char *path, char *status,
                            size_t status_n)
{
    if (!shell || !drawing) {
        say(status, status_n, "No drawing");
        return 0;
    }
    char owned[CFG_PATH];
    const char *use = path;
    if (!use) {
        char home[CFG_PATH];
        if (!home_dir(home, sizeof home)) {
            say(status, status_n, "Cannot write settings");
            return 0;
        }
        char folder[CFG_PATH];
        int wrote = snprintf(folder, sizeof folder, "%s/.ucad", home);
        if (wrote < 0 || (size_t)wrote >= sizeof folder || !ensure_dir(folder) ||
            !global_path(owned, sizeof owned)) {
            say(status, status_n, "Cannot write settings");
            return 0;
        }
        use = owned;
    }
    ParseOut parsed;
    memset(&parsed, 0, sizeof parsed);
    int missing = 0;
    char *text = read_all(use, &missing);
    if (text) {
        if (!parse_document(text, &parsed)) {
            free_parse(&parsed);
            memset(&parsed, 0, sizeof parsed);
        }
        free(text);
    } else if (!missing) {
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    EmitCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.shell = shell;
    ctx.drawing = drawing;
    ctx.auth = parsed.auth;
    int ok = write_json(use, 0600, emit_document, &ctx, status, status_n);
    free_parse(&parsed);
    if (ok) {
        say(status, status_n, "Saved global_settings.json");
    }
    return ok;
}

int ucad_config_save_project(const UcadShell *shell, const UcadDrawing *drawing, char *status, size_t status_n)
{
    if (!shell || !drawing) {
        say(status, status_n, "No drawing");
        return 0;
    }
    char dir[CFG_PATH];
    if (!project_dir(drawing, dir, sizeof dir)) {
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    char uprj[CFG_PATH];
    char stem[256];
    int found = find_uprj(dir, uprj, sizeof uprj, stem, sizeof stem);
    if (found < 0) {
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    if (found == 0) {
        say(status, status_n, "Drawing not associated with a product");
        return 0;
    }
    int missing = 0;
    char *text = read_all(uprj, &missing);
    if (!text) {
        say(status, status_n, "Cannot read project");
        return 0;
    }
    ParseOut parsed;
    memset(&parsed, 0, sizeof parsed);
    int ok = parse_document(text, &parsed);
    free(text);
    if (!ok) {
        free_parse(&parsed);
        say(status, status_n, "Cannot read project");
        return 0;
    }
    if (!remember_drawing(&parsed, drawing)) {
        free_parse(&parsed);
        say(status, status_n, "Cannot write settings");
        return 0;
    }
    EmitCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.shell = shell;
    ctx.drawing = drawing;
    ctx.project_name = stem;
    ctx.files = parsed.files;
    ctx.file_count = parsed.file_count;
    ctx.repository = parsed.repository;
    ok = write_json(uprj, 0644, emit_document, &ctx, status, status_n);
    free_parse(&parsed);
    if (!ok) {
        return 0;
    }
    int wrote = snprintf(status, status_n, "Saved %s.uprj", stem);
    if (!status || status_n == 0 || wrote < 0 || (size_t)wrote >= status_n) {
        say(status, status_n, "Saved project");
    }
    return 1;
}

static void restore_startup(UcadShell *shell, UcadDrawing *drawing)
{
    if (shell) {
        shell->grid_intensity = 100;
        shell->menu_opacity = 95;
        for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
            shell->status_show[i] = 1;
        }
    }
    if (!drawing) {
        return;
    }
    int was = drawing->modified;
    drawing->lunits = 2;
    drawing->luprec = 4;
    drawing->aunits = 0;
    drawing->auprec = 0;
    drawing->insunits = 0;
    drawing->angbase = 0.0;
    drawing->angdir = 0;
    drawing->lightingunits = 0;
    ucad_hatch_reset(drawing);
    ucad_line_reset(drawing);
    ucad_dim_reset(drawing);
    drawing->modified = was;
}

static void close_dim_card(UcadShell *shell)
{
    if (!shell) {
        return;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_DIM) {
            ucad_panel_close_card(shell, i);
            return;
        }
    }
}

static void say_loaded(char *status, size_t status_n, const char *stem)
{
    if (!status || status_n == 0) {
        return;
    }
    if (!stem) {
        say(status, status_n, "Loaded global_settings.json");
        return;
    }
    int wrote = snprintf(status, status_n, "Loaded %s.uprj", stem);
    if (wrote < 0 || (size_t)wrote >= status_n) {
        say(status, status_n, "Loaded project");
    }
}

int ucad_config_load_global(UcadShell *shell, UcadDrawing *drawing, char *status, size_t status_n)
{
    if (!shell || !drawing) {
        say(status, status_n, "No drawing");
        return 0;
    }
    char path[CFG_PATH];
    if (!global_path(path, sizeof path)) {
        say(status, status_n, "Cannot read global settings");
        return 0;
    }
    int missing = 0;
    char *text = read_all(path, &missing);
    if (!text) {
        if (!missing) {
            say(status, status_n, "Cannot read global settings");
            return 0;
        }
        restore_startup(shell, drawing);
        shell->project_settings = 0;
        say_loaded(status, status_n, NULL);
        return 1;
    }
    ParseOut parsed;
    memset(&parsed, 0, sizeof parsed);
    int ok = parse_document(text, &parsed);
    free(text);
    if (!ok) {
        free_parse(&parsed);
        say(status, status_n, "Cannot read global settings");
        return 0;
    }
    restore_startup(shell, drawing);
    apply_values(shell, drawing, &parsed.values, 1);
    free_parse(&parsed);
    shell->project_settings = 0;
    say_loaded(status, status_n, NULL);
    return 1;
}

int ucad_config_load_project(UcadShell *shell, UcadDrawing *drawing, char *status, size_t status_n)
{
    if (!shell || !drawing) {
        say(status, status_n, "No drawing");
        return 0;
    }
    char dir[CFG_PATH];
    if (!project_dir(drawing, dir, sizeof dir)) {
        say(status, status_n, "Cannot read project");
        return 0;
    }
    char uprj[CFG_PATH];
    char stem[256];
    int found = find_uprj(dir, uprj, sizeof uprj, stem, sizeof stem);
    if (found < 0) {
        say(status, status_n, "Cannot read project");
        return 0;
    }
    if (found == 0) {
        say(status, status_n, "Drawing not associated with a product");
        return 0;
    }
    int missing = 0;
    char *text = read_all(uprj, &missing);
    if (!text) {
        say(status, status_n, "Cannot read project");
        return 0;
    }
    ParseOut parsed;
    memset(&parsed, 0, sizeof parsed);
    int ok = parse_document(text, &parsed);
    free(text);
    if (!ok) {
        free_parse(&parsed);
        say(status, status_n, "Cannot read project");
        return 0;
    }
    apply_values(shell, drawing, &parsed.values, 1);
    free_parse(&parsed);
    shell->project_settings = 1;
    say_loaded(status, status_n, stem);
    return 1;
}

int ucad_config_close_project(UcadShell *shell, UcadDrawing *drawing)
{
    if (!shell || !drawing || !shell->project_settings) {
        return 0;
    }
    char path[CFG_PATH];
    if (!global_path(path, sizeof path)) {
        return 0;
    }
    int missing = 0;
    char *text = read_all(path, &missing);
    if (!text) {
        if (!missing) {
            return 0;
        }
        restore_startup(shell, drawing);
    } else {
        ParseOut parsed;
        memset(&parsed, 0, sizeof parsed);
        int ok = parse_document(text, &parsed);
        free(text);
        if (!ok) {
            free_parse(&parsed);
            return 0;
        }
        restore_startup(shell, drawing);
        apply_values(shell, drawing, &parsed.values, 1);
        free_parse(&parsed);
    }
    shell->project_settings = 0;
    close_dim_card(shell);
    return 1;
}
