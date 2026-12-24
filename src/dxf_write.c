#include "ucad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ASCII or binary DXF. The bytes are written to a sibling .tmp file and renamed
 * into place, so a failed write leaves any previous file untouched. Binary files
 * start with the 22-byte AutoCAD sentinel. Group 280 is a 16-bit integer. */

static const double k_pi = 3.14159265358979323846;

typedef struct Writer {
    FILE *fp;
    int unwritten;
    int failed;
    int binary;
} Writer;

static const unsigned char k_dxf_sentinel[22] = {
    'A', 'u', 't', 'o', 'C', 'A', 'D', ' ', 'B', 'i', 'n', 'a', 'r', 'y', ' ', 'D', 'X', 'F', '\r', '\n', 0x1A, 0x00};

static int name_is(const char *value, const char *want)
{
    if (!value || !want) {
        return 0;
    }
    while (*value && *want) {
        unsigned char ca = (unsigned char)*value++;
        unsigned char cb = (unsigned char)*want++;
        if (tolower(ca) != tolower(cb)) {
            return 0;
        }
    }
    return *value == 0 && *want == 0;
}

static int range_ok(int index, int count, int limit)
{
    if (count < 0 || index < 0) {
        return 0;
    }
    if (count == 0) {
        return 1;
    }
    if (index > limit) {
        return 0;
    }
    return count <= limit - index;
}

static int vert_span(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity->nvert <= 0) {
        return 1;
    }
    if (!drawing->verts) {
        return 0;
    }
    return range_ok(entity->vert0, entity->nvert, drawing->vert_count);
}

static const char *ent_str(const UcadDrawing *drawing, int offset)
{
    if (!drawing->strings || offset < 0 || offset >= drawing->string_len) {
        return "";
    }
    return drawing->strings + offset;
}

static const char *layer_name(const UcadDrawing *drawing, int index)
{
    if (!drawing->layers || index < 0 || index >= drawing->layer_count || !drawing->layers[index].name[0]) {
        return "0";
    }
    return drawing->layers[index].name;
}

static int differs(double value, double other)
{
    return fabs(value - other) > 1.0e-12;
}

static void emit_code(Writer *w, int code)
{
    if (w->failed) {
        return;
    }
    if (fprintf(w->fp, "%d\n", code) < 0) {
        w->failed = 1;
    }
}

static void emit_raw(Writer *w, const char *text)
{
    if (w->failed) {
        return;
    }
    if (!text) {
        text = "";
    }
    for (const char *scan = text; *scan; scan++) {
        char ch = (*scan == '\n' || *scan == '\r') ? ' ' : *scan;
        if (fputc(ch, w->fp) == EOF) {
            w->failed = 1;
            return;
        }
    }
    if (fputc('\n', w->fp) == EOF) {
        w->failed = 1;
    }
}

static void emit_pair(Writer *w, int code, const char *text)
{
    if (w->binary) {
        if (!ucad_dxf_write_string(w->fp, code, text)) {
            w->failed = 1;
        }
        return;
    }
    emit_code(w, code);
    emit_raw(w, text);
}

static void emit_int(Writer *w, int code, int value)
{
    if (w->binary) {
        if (!ucad_dxf_write_int(w->fp, code, value)) {
            w->failed = 1;
        }
        return;
    }
    char buf[32];
    snprintf(buf, sizeof buf, "%d", value);
    emit_pair(w, code, buf);
}

static void emit_real(Writer *w, int code, double value)
{
    if (w->binary) {
        if (!ucad_dxf_write_real(w->fp, code, value)) {
            w->failed = 1;
        }
        return;
    }
    char buf[64];
    snprintf(buf, sizeof buf, "%.17g", value);
    emit_pair(w, code, buf);
}

static void emit_endsec(Writer *w)
{
    emit_pair(w, 0, "ENDSEC");
}

static int extrusion_is_identity(const UcadEntity *entity)
{
    return fabs(entity->nx) < 1.0e-9 && fabs(entity->ny) < 1.0e-9 && entity->nz > 0.0;
}

static void emit_common(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    emit_pair(w, 8, layer_name(drawing, entity->layer));
    if (entity->ltype == -2) {
        emit_pair(w, 6, "BYBLOCK");
    } else if (entity->ltype == -3) {
        emit_pair(w, 6, "CONTINUOUS");
    } else if (entity->ltype >= 0) {
        const char *name = "CONTINUOUS";
        if (drawing->ltypes && entity->ltype < drawing->ltype_count && drawing->ltypes[entity->ltype].name[0]) {
            name = drawing->ltypes[entity->ltype].name;
        }
        emit_pair(w, 6, name);
    }
    if (entity->color != 256) {
        emit_int(w, 62, entity->color);
    }
    if (entity->truecolor >= 0) {
        emit_int(w, 420, entity->truecolor);
    }
    if (differs(entity->ltscale, 1.0)) {
        emit_real(w, 48, entity->ltscale);
    }
    if (entity->weight != -1) {
        emit_int(w, 370, entity->weight);
    }
    if (drawing->styles && entity->style >= 0 && entity->style < drawing->style_count &&
        drawing->styles[entity->style].name[0]) {
        emit_pair(w, 7, drawing->styles[entity->style].name);
    }
    if (!extrusion_is_identity(entity)) {
        emit_real(w, 210, entity->nx);
        emit_real(w, 220, entity->ny);
        emit_real(w, 230, entity->nz);
    }
}

static void emit_xyz(Writer *w, int xcode, double x, int ycode, double y, int zcode, double z)
{
    emit_real(w, xcode, x);
    emit_real(w, ycode, y);
    if (z != 0.0) {
        emit_real(w, zcode, z);
    }
}

static void refuse(Writer *w)
{
    w->unwritten++;
}

static void write_poly(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity->nvert < 2 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    const UcadVertex *vert = drawing->verts + entity->vert0;
    int old = (entity->flags & UCAD_POLY_SPLINE) != 0;
    for (int i = 0; i < entity->nvert; i++) {
        if (vert[i].flags != 0) {
            old = 1;
        }
        if (fabs(vert[i].z - vert[0].z) > 1.0e-9) {
            old = 1;
        }
    }
    if (old) {
        emit_pair(w, 0, "POLYLINE");
        emit_common(w, drawing, entity);
        emit_int(w, 66, 1);
        emit_int(w, 70, entity->flags);
        emit_real(w, 10, 0.0);
        emit_real(w, 20, 0.0);
        for (int i = 0; i < entity->nvert; i++) {
            emit_pair(w, 0, "VERTEX");
            emit_pair(w, 8, layer_name(drawing, entity->layer));
            emit_xyz(w, 10, vert[i].x, 20, vert[i].y, 30, vert[i].z);
            if (vert[i].sw != 0.0) {
                emit_real(w, 40, vert[i].sw);
            }
            if (vert[i].ew != 0.0) {
                emit_real(w, 41, vert[i].ew);
            }
            if (vert[i].bulge != 0.0) {
                emit_real(w, 42, vert[i].bulge);
            }
            if (vert[i].flags != 0) {
                emit_int(w, 70, vert[i].flags);
            }
        }
        emit_pair(w, 0, "SEQEND");
        return;
    }
    emit_pair(w, 0, "LWPOLYLINE");
    emit_common(w, drawing, entity);
    emit_int(w, 90, entity->nvert);
    emit_int(w, 70, entity->flags);
    if (vert[0].z != 0.0) {
        emit_real(w, 38, vert[0].z);
    }
    for (int i = 0; i < entity->nvert; i++) {
        emit_real(w, 10, vert[i].x);
        emit_real(w, 20, vert[i].y);
        if (vert[i].bulge != 0.0) {
            emit_real(w, 42, vert[i].bulge);
        }
        if (vert[i].sw != 0.0) {
            emit_real(w, 40, vert[i].sw);
        }
        if (vert[i].ew != 0.0) {
            emit_real(w, 41, vert[i].ew);
        }
    }
}

static void emit_mtext_body(Writer *w, const char *text)
{
    char encoded[16384];
    int n = 0;
    if (!text) {
        text = "";
    }
    for (int i = 0; text[i] && n < (int)sizeof encoded - 3; i++) {
        if (text[i] == '\r') {
            if (n + 2 >= (int)sizeof encoded) {
                break;
            }
            encoded[n++] = '\\';
            encoded[n++] = 'P';
            if (text[i + 1] == '\n') {
                i++;
            }
            continue;
        }
        if (text[i] == '\n') {
            if (n + 2 >= (int)sizeof encoded) {
                break;
            }
            encoded[n++] = '\\';
            encoded[n++] = 'P';
            continue;
        }
        encoded[n++] = text[i];
    }
    encoded[n] = 0;
    emit_pair(w, 1, encoded);
}

static void write_text(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    int attrib = (entity->flags & UCAD_TEXT_ATTRIB) != 0;
    int mtext = (entity->flags & UCAD_TEXT_MTEXT) != 0;
    const char *type = attrib ? "ATTRIB" : (mtext ? "MTEXT" : "TEXT");
    emit_pair(w, 0, type);
    emit_common(w, drawing, entity);
    emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
    emit_real(w, 40, entity->u0);
    if (mtext) {
        emit_mtext_body(w, ent_str(drawing, entity->text0));
        if (entity->u2 > 0.0) {
            emit_real(w, 41, entity->u2);
        }
    } else {
        emit_pair(w, 1, ent_str(drawing, entity->text0));
    }
    if (attrib) {
        emit_pair(w, 2, "ATTRIB");
    }
    if (mtext) {
        if (entity->u1 != 0.0) {
            emit_real(w, 50, entity->u1 * (k_pi / 180.0));
        }
        if (entity->align_h != 0 || entity->align_v != 0) {
            int col = entity->align_h;
            int row = entity->align_v == 3 ? 0 : entity->align_v == 2 ? 1 : 2;
            if (col < 0) {
                col = 0;
            }
            if (col > 2) {
                col = 2;
            }
            emit_int(w, 71, row * 3 + col + 1);
        }
        return;
    }
    if (entity->u1 != 0.0) {
        emit_real(w, 50, entity->u1);
    }
    if (entity->align_h != 0) {
        emit_int(w, 72, entity->align_h);
    }
    if (entity->align_v != 0) {
        emit_int(w, 73, entity->align_v);
    }
    if (entity->align_h != 0 || entity->align_v != 0) {
        emit_real(w, 11, entity->x2);
        emit_real(w, 21, entity->y2);
    }
}

static void write_insert(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    const char *name = "";
    if (drawing->blocks && entity->block >= 0 && entity->block < drawing->block_count &&
        drawing->blocks[entity->block].name[0]) {
        name = drawing->blocks[entity->block].name;
    } else {
        name = ent_str(drawing, entity->text0);
    }
    if (!name[0]) {
        refuse(w);
        return;
    }
    emit_pair(w, 0, "INSERT");
    emit_common(w, drawing, entity);
    emit_pair(w, 2, name);
    emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
    if (differs(entity->u0, 1.0)) {
        emit_real(w, 41, entity->u0);
    }
    if (differs(entity->u1, entity->u0)) {
        emit_real(w, 42, entity->u1);
    }
    if (differs(entity->u2, 0.0)) {
        emit_real(w, 50, entity->u2);
    }
    if (entity->extra0 != 1) {
        emit_int(w, 70, entity->extra0);
    }
    if (entity->extra1 != 1) {
        emit_int(w, 71, entity->extra1);
    }
    if (entity->u3 != 0.0) {
        emit_real(w, 44, entity->u3);
    }
    if (entity->u4 != 0.0) {
        emit_real(w, 45, entity->u4);
    }
}

static void write_spline(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity->nvert < 2 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    const UcadVertex *vert = drawing->verts + entity->vert0;
    /* Fit points alone reload as the polyline through those points. */
    int fit = entity->extra1 == 0 && entity->extra0 <= 1;
    emit_pair(w, 0, "SPLINE");
    emit_common(w, drawing, entity);
    if (fit) {
        for (int i = 0; i < entity->nvert; i++) {
            emit_xyz(w, 11, vert[i].x, 21, vert[i].y, 31, vert[i].z);
        }
        return;
    }
    int degree = entity->extra0 < 1 ? 1 : entity->extra0;
    emit_int(w, 70, entity->flags);
    emit_int(w, 71, degree);
    if (entity->extra1 == entity->nvert + degree + 1 && drawing->scalars &&
        range_ok(entity->text0, entity->extra1, drawing->scalar_count)) {
        for (int i = 0; i < entity->extra1; i++) {
            emit_real(w, 40, drawing->scalars[entity->text0 + i]);
        }
    }
    int weighted = 0;
    for (int i = 0; i < entity->nvert; i++) {
        if (vert[i].sw > 0.0 && fabs(vert[i].sw - 1.0) > 1.0e-12) {
            weighted = 1;
        }
    }
    for (int i = 0; i < entity->nvert; i++) {
        emit_xyz(w, 10, vert[i].x, 20, vert[i].y, 30, vert[i].z);
    }
    if (weighted) {
        for (int i = 0; i < entity->nvert; i++) {
            emit_real(w, 41, vert[i].sw > 0.0 ? vert[i].sw : 1.0);
        }
    }
}

static void write_hatch(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    int solid = (entity->flags & UCAD_HATCH_SOLID) != 0;
    if (entity->nvert < 3 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    /* A non-solid hatch with no stored families would be skipped on reload. */
    if (!solid && entity->extra1 <= 0) {
        refuse(w);
        return;
    }
    if (!solid && (!drawing->patterns || !range_ok(entity->extra0, entity->extra1, drawing->pattern_count))) {
        refuse(w);
        return;
    }
    const UcadVertex *vert = drawing->verts + entity->vert0;
    int loops = 0;
    for (int i = 0; i < entity->nvert; i++) {
        if (i == 0 || (vert[i].flags & UCAD_VERT_LOOP)) {
            loops++;
        }
    }
    emit_pair(w, 0, "HATCH");
    emit_common(w, drawing, entity);
    emit_pair(w, 2, solid ? "SOLID" : "USER");
    emit_int(w, 70, solid ? 1 : 0);
    emit_int(w, 91, loops);
    int cursor = 0;
    while (cursor < entity->nvert) {
        int start = cursor;
        int closed = (vert[cursor].flags & UCAD_VERT_CLOSED) != 0;
        cursor++;
        while (cursor < entity->nvert && !(vert[cursor].flags & UCAD_VERT_LOOP)) {
            cursor++;
        }
        int count = cursor - start;
        int bulge = 0;
        for (int i = start; i < cursor; i++) {
            if (vert[i].bulge != 0.0) {
                bulge = 1;
            }
        }
        emit_int(w, 92, 2);
        emit_int(w, 72, bulge);
        emit_int(w, 73, closed);
        emit_int(w, 93, count);
        for (int i = start; i < cursor; i++) {
            emit_real(w, 10, vert[i].x);
            emit_real(w, 20, vert[i].y);
            if (vert[i].bulge != 0.0) {
                emit_real(w, 42, vert[i].bulge);
            }
        }
    }
    if (solid) {
        return;
    }
    /* Group 78 puts the reader into pattern mode before the first 53. */
    emit_int(w, 78, entity->extra1);
    for (int i = 0; i < entity->extra1; i++) {
        const UcadPattern *pat = &drawing->patterns[entity->extra0 + i];
        emit_real(w, 53, pat->angle * (180.0 / k_pi));
        emit_real(w, 43, pat->bx);
        emit_real(w, 44, pat->by);
        emit_real(w, 45, pat->ox);
        emit_real(w, 46, pat->oy);
        if (pat->ndash > 0 && drawing->scalars && range_ok(pat->dash0, pat->ndash, drawing->scalar_count)) {
            for (int d = 0; d < pat->ndash; d++) {
                emit_real(w, 49, drawing->scalars[pat->dash0 + d]);
            }
        }
    }
}

static void write_face(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity, const char *type)
{
    if (entity->nvert < 3 || entity->nvert > 4 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    static const int xcode[] = {10, 11, 12, 13};
    static const int ycode[] = {20, 21, 22, 23};
    static const int zcode[] = {30, 31, 32, 33};
    const UcadVertex *vert = drawing->verts + entity->vert0;
    emit_pair(w, 0, type);
    emit_common(w, drawing, entity);
    for (int i = 0; i < entity->nvert; i++) {
        emit_xyz(w, xcode[i], vert[i].x, ycode[i], vert[i].y, zcode[i], vert[i].z);
    }
}

static void write_mline(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity->nvert < 2 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    const char *style = ent_str(drawing, entity->text0);
    if (!style[0]) {
        style = "STANDARD";
    }
    const UcadVertex *vert = drawing->verts + entity->vert0;
    emit_pair(w, 0, "MLINE");
    emit_common(w, drawing, entity);
    emit_pair(w, 2, style);
    emit_real(w, 40, entity->u0);
    emit_int(w, 70, entity->extra1);
    emit_int(w, 71, entity->flags);
    for (int i = 0; i < entity->nvert; i++) {
        emit_xyz(w, 10, vert[i].x, 20, vert[i].y, 30, vert[i].z);
    }
}

static void write_mleader(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    const char *text = ent_str(drawing, entity->text0);
    if ((entity->nvert < 2 && !text[0]) || (entity->nvert > 0 && !vert_span(drawing, entity))) {
        refuse(w);
        return;
    }
    emit_pair(w, 0, "MULTILEADER");
    emit_common(w, drawing, entity);
    emit_pair(w, 300, "CONTEXT_DATA{");
    emit_real(w, 41, entity->u0);
    emit_real(w, 140, entity->u2);
    if (text[0]) {
        emit_int(w, 290, 1);
        emit_pair(w, 304, text);
    }
    emit_real(w, 12, entity->x);
    emit_real(w, 22, entity->y);
    double rad = entity->u1 * (k_pi / 180.0);
    emit_real(w, 13, cos(rad));
    emit_real(w, 23, sin(rad));
    if (entity->nvert >= 2) {
        const UcadVertex *vert = drawing->verts + entity->vert0;
        emit_pair(w, 302, "LEADER{");
        /* The dogleg is already part of the stored vertices. */
        emit_real(w, 40, 0.0);
        int cursor = 0;
        while (cursor < entity->nvert) {
            int start = cursor;
            cursor++;
            while (cursor < entity->nvert && !(vert[cursor].flags & UCAD_VERT_LOOP)) {
                cursor++;
            }
            emit_pair(w, 304, "LEADER_LINE{");
            for (int i = start; i < cursor; i++) {
                emit_xyz(w, 10, vert[i].x, 20, vert[i].y, 30, vert[i].z);
            }
            emit_pair(w, 305, "}");
        }
        emit_pair(w, 303, "}");
    }
    emit_pair(w, 301, "}");
}

static void write_wipeout(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (entity->nvert < 3 || !vert_span(drawing, entity)) {
        refuse(w);
        return;
    }
    /* Type 2 keeps a general polygon. Type 1 would turn two corners into a rectangle. */
    const UcadVertex *vert = drawing->verts + entity->vert0;
    emit_pair(w, 0, "WIPEOUT");
    emit_common(w, drawing, entity);
    emit_real(w, 10, 0.0);
    emit_real(w, 20, 0.0);
    emit_real(w, 11, 1.0);
    emit_real(w, 21, 0.0);
    emit_real(w, 12, 0.0);
    emit_real(w, 22, 1.0);
    emit_int(w, 280, 1);
    emit_int(w, 71, 2);
    for (int i = 0; i < entity->nvert; i++) {
        emit_real(w, 14, vert[i].x);
        emit_real(w, 24, vert[i].y);
    }
}

static void write_tolerance(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    const char *text = ent_str(drawing, entity->text0);
    if (!text[0]) {
        refuse(w);
        return;
    }
    double rad = entity->u1 * (k_pi / 180.0);
    emit_pair(w, 0, "TOLERANCE");
    emit_common(w, drawing, entity);
    emit_pair(w, 1, text);
    emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
    emit_real(w, 11, cos(rad));
    emit_real(w, 21, sin(rad));
}

static void write_line_label(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    const char *text = ent_str(drawing, entity->text0);
    if (!text[0]) {
        return;
    }
    char buf[256];
    int n = 0;
    for (int i = 0; text[i] && n < 255; i++) {
        char ch = text[i];
        if (ch == '\n' || ch == '\r') {
            continue;
        }
        buf[n++] = ch;
    }
    buf[n] = 0;
    if (!buf[0]) {
        return;
    }
    emit_pair(w, 1001, "UCAD");
    emit_pair(w, 1000, buf);
    emit_real(w, 1040, entity->u3);
    emit_real(w, 1040, entity->u4);
    emit_real(w, 1040, entity->u2);
}

static int entity_index(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!drawing || !drawing->entities || !entity || entity < drawing->entities) {
        return -1;
    }
    int index = (int)(entity - drawing->entities);
    if (index < 0 || index >= drawing->ent_count) {
        return -1;
    }
    return index;
}

static void dim_block_name(const UcadEntity *entity, const UcadDrawing *drawing, char *out, size_t out_n)
{
    int index = entity_index(drawing, entity);
    if (index < 0) {
        index = 0;
    }
    snprintf(out, out_n, "*D%d", index);
}

static UcadEntity dim_look(const UcadEntity *entity)
{
    UcadEntity look = *entity;
    look.text0 = -1;
    look.block = -1;
    look.nx = 0.0;
    look.ny = 0.0;
    look.nz = 1.0;
    look.z = 0.0;
    look.z2 = 0.0;
    look.flags = 0;
    look.style = -1;
    return look;
}

static void write_entity(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity);

static void write_dim_line(Writer *w, const UcadDrawing *drawing, const UcadEntity *look, double x0, double y0,
                           double x1, double y1)
{
    UcadEntity line = *look;
    line.kind = UCAD_ENT_LINE;
    line.x = x0;
    line.y = y0;
    line.x2 = x1;
    line.y2 = y1;
    write_entity(w, drawing, &line);
}

static void write_dim_solid(Writer *w, const UcadDrawing *drawing, const UcadEntity *look, const double *tri)
{
    emit_pair(w, 0, "SOLID");
    UcadEntity face = *look;
    face.kind = UCAD_ENT_SOLID;
    emit_common(w, drawing, &face);
    emit_real(w, 10, tri[0]);
    emit_real(w, 20, tri[1]);
    emit_real(w, 11, tri[2]);
    emit_real(w, 21, tri[3]);
    emit_real(w, 12, tri[4]);
    emit_real(w, 22, tri[5]);
    emit_real(w, 13, tri[4]);
    emit_real(w, 23, tri[5]);
}

static void write_dim_text(Writer *w, const UcadDrawing *drawing, const UcadEntity *look, const UcadDimGeom *geom)
{
    if (!geom->text[0]) {
        return;
    }
    double width = (double)ucad_text_width(geom->text, 1.0f) * geom->text_h / 8.0;
    if (!(width > 0.0)) {
        width = 0.6 * geom->text_h * (double)strlen(geom->text);
    }
    double left = geom->text_x - 0.5 * width;
    double base = geom->text_y - 0.5 * geom->text_h;
    emit_pair(w, 0, "TEXT");
    UcadEntity text = *look;
    text.kind = UCAD_ENT_TEXT;
    emit_common(w, drawing, &text);
    emit_xyz(w, 10, left, 20, base, 30, 0.0);
    emit_real(w, 40, geom->text_h);
    emit_pair(w, 1, geom->text);
}

static void write_dim_arc(Writer *w, const UcadDrawing *drawing, const UcadEntity *look, const UcadDimGeom *geom)
{
    if (!geom->arc_dim || !(geom->arc_r > 0.0)) {
        return;
    }
    double sweep = (geom->arc_a1 - geom->arc_a0) * (180.0 / k_pi);
    double start = geom->arc_a0 * (180.0 / k_pi);
    start = fmod(start, 360.0);
    if (start < 0.0) {
        start += 360.0;
    }
    double end = fmod(start + sweep, 360.0);
    if (end < 0.0) {
        end += 360.0;
    }
    UcadEntity arc = *look;
    arc.kind = UCAD_ENT_ARC;
    arc.x = geom->arc_cx;
    arc.y = geom->arc_cy;
    arc.u0 = geom->arc_r;
    arc.u1 = start;
    arc.u2 = end;
    write_entity(w, drawing, &arc);
}

static void write_dim_block(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity, const UcadDimGeom *geom)
{
    char name[32];
    dim_block_name(entity, drawing, name, sizeof name);
    UcadEntity look = dim_look(entity);
    emit_pair(w, 0, "BLOCK");
    emit_pair(w, 8, layer_name(drawing, entity->layer));
    emit_pair(w, 2, name);
    emit_int(w, 70, 1);
    emit_real(w, 10, 0.0);
    emit_real(w, 20, 0.0);
    emit_pair(w, 3, name);
    if (geom->arc_dim) {
        write_dim_line(w, drawing, &look, geom->ext0[0], geom->ext0[1], geom->ext0[2], geom->ext0[3]);
        write_dim_line(w, drawing, &look, geom->ext1[0], geom->ext1[1], geom->ext1[2], geom->ext1[3]);
        write_dim_arc(w, drawing, &look, geom);
        write_dim_solid(w, drawing, &look, geom->arrow0);
        write_dim_solid(w, drawing, &look, geom->arrow1);
        write_dim_text(w, drawing, &look, geom);
        emit_pair(w, 0, "ENDBLK");
        return;
    }
    if (geom->radial) {
        write_dim_line(w, drawing, &look, geom->dim[0], geom->dim[1], geom->dim[2], geom->dim[3]);
        write_dim_solid(w, drawing, &look, geom->arrow0);
        if (!geom->one_arrow) {
            write_dim_solid(w, drawing, &look, geom->arrow1);
        }
        write_dim_text(w, drawing, &look, geom);
        emit_pair(w, 0, "ENDBLK");
        return;
    }
    write_dim_line(w, drawing, &look, geom->ext0[0], geom->ext0[1], geom->ext0[2], geom->ext0[3]);
    write_dim_line(w, drawing, &look, geom->ext1[0], geom->ext1[1], geom->ext1[2], geom->ext1[3]);
    write_dim_line(w, drawing, &look, geom->dim[0], geom->dim[1], geom->dim[2], geom->dim[3]);
    write_dim_solid(w, drawing, &look, geom->arrow0);
    write_dim_solid(w, drawing, &look, geom->arrow1);
    write_dim_text(w, drawing, &look, geom);
    emit_pair(w, 0, "ENDBLK");
}

static void write_dimension(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    UcadDimGeom geom;
    if (!ucad_dim_geom(drawing, entity, &geom)) {
        refuse(w);
        return;
    }
    char name[32];
    dim_block_name(entity, drawing, name, sizeof name);
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    ucad_line_world(entity, &x1, &y1, &x2, &y2);
    if (entity->flags == UCAD_DIM_RADIUS || entity->flags == UCAD_DIM_DIAMETER) {
        emit_pair(w, 0, "DIMENSION");
        emit_common(w, drawing, entity);
        emit_pair(w, 2, name);
        emit_real(w, 10, x1);
        emit_real(w, 20, y1);
        emit_real(w, 11, geom.text_x);
        emit_real(w, 21, geom.text_y);
        emit_real(w, 15, x2);
        emit_real(w, 25, y2);
        emit_int(w, 70, entity->flags == UCAD_DIM_DIAMETER ? 3 : 4);
        const char *radial_over = ent_str(drawing, entity->text0);
        if (radial_over[0]) {
            emit_pair(w, 1, radial_over);
        }
        emit_pair(w, 3, "STANDARD");
        return;
    }
    if (entity->flags == UCAD_DIM_ANGULAR) {
        double mid = (geom.arc_a0 + geom.arc_a1) * 0.5;
        double ax = geom.arc_cx + geom.arc_r * cos(mid);
        double ay = geom.arc_cy + geom.arc_r * sin(mid);
        emit_pair(w, 0, "DIMENSION");
        emit_common(w, drawing, entity);
        emit_pair(w, 2, name);
        emit_real(w, 10, ax);
        emit_real(w, 20, ay);
        emit_real(w, 11, geom.text_x);
        emit_real(w, 21, geom.text_y);
        emit_real(w, 13, x2);
        emit_real(w, 23, y2);
        emit_real(w, 14, entity->u0);
        emit_real(w, 24, entity->u1);
        emit_real(w, 15, x1);
        emit_real(w, 25, y1);
        emit_int(w, 70, 5);
        const char *angle_over = ent_str(drawing, entity->text0);
        if (angle_over[0]) {
            emit_pair(w, 1, angle_over);
        }
        emit_pair(w, 3, "STANDARD");
        return;
    }
    emit_pair(w, 0, "DIMENSION");
    emit_common(w, drawing, entity);
    emit_pair(w, 2, name);
    emit_real(w, 10, (geom.dim[0] + geom.dim[2]) * 0.5);
    emit_real(w, 20, (geom.dim[1] + geom.dim[3]) * 0.5);
    emit_real(w, 11, geom.text_x);
    emit_real(w, 21, geom.text_y);
    emit_real(w, 13, x1);
    emit_real(w, 23, y1);
    emit_real(w, 14, x2);
    emit_real(w, 24, y2);
    emit_real(w, 50, entity->u2);
    emit_int(w, 70, 0);
    const char *over = ent_str(drawing, entity->text0);
    if (over[0]) {
        emit_pair(w, 1, over);
    }
    emit_pair(w, 3, "STANDARD");
}

static void write_entity(Writer *w, const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (w->failed || entity->kind == UCAD_ENT_NONE) {
        return;
    }
    switch (entity->kind) {
    case UCAD_ENT_LINE:
        emit_pair(w, 0, "LINE");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_xyz(w, 11, entity->x2, 21, entity->y2, 31, entity->z2);
        write_line_label(w, drawing, entity);
        break;
    case UCAD_ENT_POINT:
        emit_pair(w, 0, "POINT");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        break;
    case UCAD_ENT_CIRCLE:
        emit_pair(w, 0, "CIRCLE");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_real(w, 40, entity->u0);
        break;
    case UCAD_ENT_ARC:
        emit_pair(w, 0, "ARC");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_real(w, 40, entity->u0);
        emit_real(w, 50, entity->u1);
        emit_real(w, 51, entity->u2);
        break;
    case UCAD_ENT_ELLIPSE:
        emit_pair(w, 0, "ELLIPSE");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_real(w, 11, entity->x2);
        emit_real(w, 21, entity->y2);
        emit_real(w, 40, entity->u0);
        emit_real(w, 41, entity->u1);
        emit_real(w, 42, entity->u2);
        break;
    case UCAD_ENT_POLY:
        write_poly(w, drawing, entity);
        break;
    case UCAD_ENT_TEXT:
        write_text(w, drawing, entity);
        break;
    case UCAD_ENT_INSERT:
        write_insert(w, drawing, entity);
        break;
    case UCAD_ENT_SPLINE:
        write_spline(w, drawing, entity);
        break;
    case UCAD_ENT_HATCH:
        write_hatch(w, drawing, entity);
        break;
    case UCAD_ENT_XLINE:
        emit_pair(w, 0, "XLINE");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_xyz(w, 11, entity->x2, 21, entity->y2, 31, entity->z2);
        break;
    case UCAD_ENT_RAY:
        emit_pair(w, 0, "RAY");
        emit_common(w, drawing, entity);
        emit_xyz(w, 10, entity->x, 20, entity->y, 30, entity->z);
        emit_xyz(w, 11, entity->x2, 21, entity->y2, 31, entity->z2);
        break;
    case UCAD_ENT_SOLID:
        write_face(w, drawing, entity, "SOLID");
        break;
    case UCAD_ENT_TRACE:
        write_face(w, drawing, entity, "TRACE");
        break;
    case UCAD_ENT_MLINE:
        write_mline(w, drawing, entity);
        break;
    case UCAD_ENT_MLEADER:
        write_mleader(w, drawing, entity);
        break;
    case UCAD_ENT_WIPEOUT:
        write_wipeout(w, drawing, entity);
        break;
    case UCAD_ENT_TOLERANCE:
        write_tolerance(w, drawing, entity);
        break;
    case UCAD_ENT_DIM:
        write_dimension(w, drawing, entity);
        break;
    default:
        refuse(w);
        break;
    }
}

static void write_header(Writer *w, const UcadDrawing *drawing)
{
    emit_pair(w, 0, "SECTION");
    emit_pair(w, 2, "HEADER");
    emit_pair(w, 9, "$ACADVER");
    emit_pair(w, 1, "AC1015");
    emit_pair(w, 9, "$INSUNITS");
    emit_int(w, 70, drawing->insunits);
    emit_pair(w, 9, "$LUNITS");
    emit_int(w, 70, drawing->lunits);
    emit_pair(w, 9, "$LUPREC");
    emit_int(w, 70, drawing->luprec);
    emit_pair(w, 9, "$AUNITS");
    emit_int(w, 70, drawing->aunits);
    emit_pair(w, 9, "$AUPREC");
    emit_int(w, 70, drawing->auprec);
    emit_pair(w, 9, "$ANGBASE");
    emit_real(w, 50, drawing->angbase);
    emit_pair(w, 9, "$ANGDIR");
    emit_int(w, 70, drawing->angdir ? 1 : 0);
    emit_pair(w, 9, "$LIGHTINGUNITS");
    emit_int(w, 70, drawing->lightingunits);
    emit_pair(w, 9, "$UCADHPNAME");
    emit_pair(w, 1, drawing->hatch_pattern[0] ? drawing->hatch_pattern : "ANSI31");
    emit_pair(w, 9, "$UCADHPSCALE");
    emit_real(w, 40, drawing->hatch_scale > 0.0 ? drawing->hatch_scale : 1.0);
    emit_pair(w, 9, "$UCADHPANG");
    emit_real(w, 40, drawing->hatch_angle);
    emit_pair(w, 9, "$UCADHPBG");
    emit_int(w, 70, drawing->hatch_bg);
    emit_pair(w, 9, "$UCADHPTRANS");
    emit_int(w, 70, drawing->hatch_trans);
    emit_pair(w, 9, "$UCADHPASSOC");
    emit_int(w, 70, drawing->hatch_assoc ? 1 : 0);
    emit_pair(w, 9, "$UCADHPISLAND");
    emit_int(w, 70, drawing->hatch_island ? 1 : 0);
    emit_pair(w, 9, "$UCADHPORDER");
    emit_int(w, 70, drawing->hatch_order);
    emit_pair(w, 9, "$UCADHPGAP");
    emit_real(w, 40, drawing->hatch_gap);
    emit_pair(w, 9, "$CLAYER");
    emit_pair(w, 8, layer_name(drawing, drawing->current_layer));
    emit_pair(w, 9, "$LTSCALE");
    emit_real(w, 40, drawing->ltscale);
    emit_pair(w, 9, "$LWDISPLAY");
    emit_int(w, 290, drawing->lwdisplay ? 1 : 0);
    emit_pair(w, 9, "$PDMODE");
    emit_int(w, 70, drawing->pdmode);
    emit_pair(w, 9, "$PDSIZE");
    emit_real(w, 40, drawing->pdsize);
    emit_pair(w, 9, "$DIMTXT");
    emit_real(w, 40, drawing->dimtxt);
    emit_pair(w, 9, "$DIMSCALE");
    emit_real(w, 40, drawing->dimscale);
    emit_pair(w, 9, "$DIMLAYER");
    emit_pair(w, 1, drawing->dimlayer[0] ? drawing->dimlayer : ".");
    emit_endsec(w);
}

static void write_layers(Writer *w, const UcadDrawing *drawing)
{
    int count = 0;
    for (int i = 0; i < drawing->layer_count; i++) {
        if (drawing->layers && drawing->layers[i].name[0]) {
            count++;
        }
    }
    emit_pair(w, 0, "TABLE");
    emit_pair(w, 2, "LAYER");
    emit_int(w, 70, count);
    if (!drawing->layers) {
        emit_pair(w, 0, "ENDTAB");
        return;
    }
    for (int i = 0; i < drawing->layer_count; i++) {
        const UcadLayer *layer = &drawing->layers[i];
        if (!layer->name[0]) {
            continue;
        }
        int color = layer->color > 0 ? layer->color : 7;
        if (layer->off) {
            color = -color;
        }
        emit_pair(w, 0, "LAYER");
        emit_pair(w, 2, layer->name);
        emit_int(w, 70, layer->frozen ? 1 : 0);
        emit_int(w, 62, color);
        emit_int(w, 370, layer->lineweight);
        if (layer->ltype_name[0]) {
            emit_pair(w, 6, layer->ltype_name);
        }
    }
    emit_pair(w, 0, "ENDTAB");
}

static void write_ltypes(Writer *w, const UcadDrawing *drawing)
{
    int count = 0;
    for (int i = 0; i < drawing->ltype_count; i++) {
        if (drawing->ltypes && drawing->ltypes[i].name[0]) {
            count++;
        }
    }
    emit_pair(w, 0, "TABLE");
    emit_pair(w, 2, "LTYPE");
    emit_int(w, 70, count);
    if (!drawing->ltypes) {
        emit_pair(w, 0, "ENDTAB");
        return;
    }
    for (int i = 0; i < drawing->ltype_count; i++) {
        const UcadLtype *ltype = &drawing->ltypes[i];
        if (!ltype->name[0]) {
            continue;
        }
        int dashes = 0;
        if (ltype->ndash > 0 && drawing->scalars && range_ok(ltype->dash0, ltype->ndash, drawing->scalar_count)) {
            dashes = ltype->ndash;
        }
        double length = 0.0;
        for (int d = 0; d < dashes; d++) {
            length += fabs(drawing->scalars[ltype->dash0 + d]);
        }
        emit_pair(w, 0, "LTYPE");
        emit_pair(w, 2, ltype->name);
        emit_int(w, 70, 0);
        emit_int(w, 73, dashes);
        emit_real(w, 40, length);
        for (int d = 0; d < dashes; d++) {
            emit_real(w, 49, drawing->scalars[ltype->dash0 + d]);
        }
    }
    emit_pair(w, 0, "ENDTAB");
}

static void write_styles(Writer *w, const UcadDrawing *drawing)
{
    int count = 0;
    for (int i = 0; i < drawing->style_count; i++) {
        if (drawing->styles && drawing->styles[i].name[0]) {
            count++;
        }
    }
    emit_pair(w, 0, "TABLE");
    emit_pair(w, 2, "STYLE");
    emit_int(w, 70, count);
    if (!drawing->styles) {
        emit_pair(w, 0, "ENDTAB");
        return;
    }
    for (int i = 0; i < drawing->style_count; i++) {
        const UcadStyle *style = &drawing->styles[i];
        if (!style->name[0]) {
            continue;
        }
        double width = style->width > 0.0 ? style->width : 1.0;
        emit_pair(w, 0, "STYLE");
        emit_pair(w, 2, style->name);
        emit_int(w, 70, 0);
        emit_real(w, 40, style->height);
        emit_real(w, 41, width);
        emit_real(w, 50, style->oblique);
    }
    emit_pair(w, 0, "ENDTAB");
}

static void write_appids(Writer *w)
{
    emit_pair(w, 0, "TABLE");
    emit_pair(w, 2, "APPID");
    emit_int(w, 70, 1);
    emit_pair(w, 0, "APPID");
    emit_pair(w, 2, "UCAD");
    emit_int(w, 70, 0);
    emit_pair(w, 0, "ENDTAB");
}

static void write_tables(Writer *w, const UcadDrawing *drawing)
{
    emit_pair(w, 0, "SECTION");
    emit_pair(w, 2, "TABLES");
    write_appids(w);
    write_layers(w, drawing);
    write_ltypes(w, drawing);
    write_styles(w, drawing);
    emit_endsec(w);
}

static void write_blocks(Writer *w, const UcadDrawing *drawing)
{
    emit_pair(w, 0, "SECTION");
    emit_pair(w, 2, "BLOCKS");
    if (drawing->blocks) {
        for (int i = 0; i < drawing->block_count; i++) {
            const UcadBlock *block = &drawing->blocks[i];
            if (name_is(block->name, "*MODEL_SPACE") || name_is(block->name, "*PAPER_SPACE")) {
                continue;
            }
            emit_pair(w, 0, "BLOCK");
            emit_pair(w, 2, block->name);
            emit_int(w, 70, 0);
            emit_real(w, 10, block->base_x);
            emit_real(w, 20, block->base_y);
            emit_pair(w, 3, block->name);
            if (drawing->entities && range_ok(block->ent0, block->nent, drawing->ent_count)) {
                for (int e = 0; e < block->nent; e++) {
                    write_entity(w, drawing, &drawing->entities[block->ent0 + e]);
                }
            }
            emit_pair(w, 0, "ENDBLK");
        }
    }
    if (drawing->entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            const UcadEntity *entity = &drawing->entities[i];
            if (entity->kind != UCAD_ENT_DIM) {
                continue;
            }
            UcadDimGeom geom;
            if (!ucad_dim_geom(drawing, entity, &geom)) {
                continue;
            }
            write_dim_block(w, drawing, entity, &geom);
        }
    }
    emit_endsec(w);
}

static void write_model(Writer *w, const UcadDrawing *drawing)
{
    emit_pair(w, 0, "SECTION");
    emit_pair(w, 2, "ENTITIES");
    if (drawing->entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            const UcadEntity *entity = &drawing->entities[i];
            if (entity->kind == UCAD_ENT_NONE || entity->block_owned) {
                continue;
            }
            write_entity(w, drawing, entity);
        }
    }
    emit_endsec(w);
}

static void write_objects(Writer *w, const UcadDrawing *drawing)
{
    if (drawing->mstyle_count <= 0 || !drawing->mstyles) {
        return;
    }
    emit_pair(w, 0, "SECTION");
    emit_pair(w, 2, "OBJECTS");
    for (int i = 0; i < drawing->mstyle_count; i++) {
        const UcadMlineStyle *style = &drawing->mstyles[i];
        if (!style->name[0]) {
            continue;
        }
        int elems = 0;
        if (style->nelem > 0 && drawing->melems && range_ok(style->elem0, style->nelem, drawing->melem_count)) {
            elems = style->nelem;
        }
        emit_pair(w, 0, "MLINESTYLE");
        emit_pair(w, 2, style->name);
        emit_int(w, 70, style->flags);
        emit_int(w, 62, style->fill_color);
        emit_real(w, 51, style->start_angle);
        emit_real(w, 52, style->end_angle);
        for (int e = 0; e < elems; e++) {
            const UcadMlineElem *elem = &drawing->melems[style->elem0 + e];
            emit_real(w, 49, elem->offset);
            emit_int(w, 62, elem->color);
            if (elem->ltype[0]) {
                emit_pair(w, 6, elem->ltype);
            }
        }
    }
    emit_endsec(w);
}

static int write_document(Writer *w, const UcadDrawing *drawing)
{
    if (w->binary && fwrite(k_dxf_sentinel, 1, sizeof k_dxf_sentinel, w->fp) != sizeof k_dxf_sentinel) {
        w->failed = 1;
        return 0;
    }
    write_header(w, drawing);
    write_tables(w, drawing);
    write_blocks(w, drawing);
    write_model(w, drawing);
    write_objects(w, drawing);
    emit_pair(w, 0, "EOF");
    return !w->failed;
}

int ucad_dxf_save_fmt(const UcadDrawing *drawing, const char *path, int binary, int *unwritten, char *error,
                      size_t error_n)
{
    if (unwritten) {
        *unwritten = 0;
    }
    if (error && error_n) {
        error[0] = 0;
    }
    if (!drawing || !path || !path[0]) {
        if (error && error_n) {
            snprintf(error, error_n, "Cannot write %s", path ? path : "");
        }
        return 0;
    }
    size_t length = strlen(path);
    char *tmp = (char *)malloc(length + 5);
    if (!tmp) {
        if (error && error_n) {
            snprintf(error, error_n, "Out of memory");
        }
        return 0;
    }
    memcpy(tmp, path, length);
    memcpy(tmp + length, ".tmp", 5);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) {
        free(tmp);
        if (error && error_n) {
            snprintf(error, error_n, "Cannot write %s", path);
        }
        return 0;
    }
    Writer writer;
    writer.fp = fp;
    writer.unwritten = 0;
    writer.failed = 0;
    writer.binary = binary ? 1 : 0;
    int ok = write_document(&writer, drawing);
    if (fclose(fp) != 0) {
        ok = 0;
    }
    if (!ok) {
        remove(tmp);
        free(tmp);
        if (error && error_n) {
            snprintf(error, error_n, "Cannot write %s", path);
        }
        return 0;
    }
#if defined(_WIN32)
    /* rename does not replace an existing file on Windows. */
    remove(path);
#endif
    if (rename(tmp, path) != 0) {
        remove(tmp);
        free(tmp);
        if (error && error_n) {
            snprintf(error, error_n, "Cannot write %s", path);
        }
        return 0;
    }
    free(tmp);
    if (unwritten) {
        *unwritten = writer.unwritten;
    }
    return 1;
}

int ucad_dxf_save(const UcadDrawing *drawing, const char *path, int *unwritten, char *error, size_t error_n)
{
    return ucad_dxf_save_fmt(drawing, path, 0, unwritten, error, error_n);
}
