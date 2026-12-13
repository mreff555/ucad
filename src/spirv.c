#include "ucad.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/*
 * SPIR-V 1.0 modules for the Vulkan backend. The Metal shaders in gpu_metal.m
 * are the other half of the same math. Push constant z is +1 on Metal and -1
 * on Vulkan because Vulkan's NDC Y points down and Metal's points up.
 *
 * Quad and line vertices live in a storage buffer. VertexId / InstanceId pick
 * the element, so the pipelines do not need vertex attributes.
 */

enum {
    SPV_CAPABILITY = 17,
    SPV_EXT_IMPORT = 11,
    SPV_MEMORY_MODEL = 14,
    SPV_ENTRY = 15,
    SPV_EXEC_MODE = 16,
    SPV_TYPE_VOID = 19,
    SPV_TYPE_BOOL = 20,
    SPV_TYPE_INT = 21,
    SPV_TYPE_FLOAT = 22,
    SPV_TYPE_VECTOR = 23,
    SPV_TYPE_IMAGE = 25,
    SPV_TYPE_SAMPLER = 26,
    SPV_TYPE_SAMPLED = 27,
    SPV_TYPE_RUNTIME_ARRAY = 29,
    SPV_TYPE_STRUCT = 30,
    SPV_TYPE_POINTER = 32,
    SPV_TYPE_FUNCTION = 33,
    SPV_CONSTANT = 43,
    SPV_FUNCTION = 54,
    SPV_FUNCTION_END = 56,
    SPV_VARIABLE = 59,
    SPV_LOAD = 61,
    SPV_STORE = 62,
    SPV_ACCESS = 65,
    SPV_DECORATE = 71,
    SPV_MEMBER_DECORATE = 72,
    SPV_SHUFFLE = 79,
    SPV_CONSTRUCT = 80,
    SPV_EXTRACT = 81,
    SPV_FADD = 129,
    SPV_FSUB = 131,
    SPV_FMUL = 133,
    SPV_FDIV = 136,
    SPV_LOGICAL_OR = 166,
    SPV_SELECT = 169,
    SPV_IEQUAL = 170,
    SPV_LABEL = 248,
    SPV_RETURN = 253,
    SPV_SAMPLE = 87
};

typedef struct SpvBld {
    uint32_t *words;
    int count;
    int cap;
    uint32_t next_id;
    int failed;
} SpvBld;

static void spv_need(SpvBld *bld, int extra)
{
    if (bld->failed || bld->count + extra <= bld->cap) {
        return;
    }
    int cap = bld->cap ? bld->cap * 2 : 256;
    while (cap < bld->count + extra) {
        cap *= 2;
    }
    uint32_t *grown = realloc(bld->words, (size_t)cap * sizeof(uint32_t));
    if (!grown) {
        bld->failed = 1;
        return;
    }
    bld->words = grown;
    bld->cap = cap;
}

static uint32_t spv_id(SpvBld *bld)
{
    return bld->next_id++;
}

static void spv_op(SpvBld *bld, uint16_t opcode, int nops, ...)
{
    if (bld->failed) {
        return;
    }
    spv_need(bld, 1 + nops);
    if (bld->failed) {
        return;
    }
    bld->words[bld->count++] = ((uint32_t)(nops + 1) << 16) | opcode;
    va_list args;
    va_start(args, nops);
    for (int i = 0; i < nops; i++) {
        bld->words[bld->count++] = va_arg(args, uint32_t);
    }
    va_end(args);
}

/* Result id, no result type. */
static uint32_t spv_r(SpvBld *bld, uint16_t opcode, uint32_t result, int nops, ...)
{
    if (bld->failed) {
        return result;
    }
    spv_need(bld, 2 + nops);
    if (bld->failed) {
        return result;
    }
    bld->words[bld->count++] = ((uint32_t)(nops + 2) << 16) | opcode;
    bld->words[bld->count++] = result;
    va_list args;
    va_start(args, nops);
    for (int i = 0; i < nops; i++) {
        bld->words[bld->count++] = va_arg(args, uint32_t);
    }
    va_end(args);
    return result;
}

/* Result type, then result id. */
static uint32_t spv_tr(SpvBld *bld, uint16_t opcode, uint32_t type, uint32_t result, int nops, ...)
{
    if (bld->failed) {
        return result;
    }
    spv_need(bld, 3 + nops);
    if (bld->failed) {
        return result;
    }
    bld->words[bld->count++] = ((uint32_t)(nops + 3) << 16) | opcode;
    bld->words[bld->count++] = type;
    bld->words[bld->count++] = result;
    va_list args;
    va_start(args, nops);
    for (int i = 0; i < nops; i++) {
        bld->words[bld->count++] = va_arg(args, uint32_t);
    }
    va_end(args);
    return result;
}

static int spv_string_words(const char *text, uint32_t *dst)
{
    size_t bytes = strlen(text) + 1;
    int words = (int)((bytes + 3) / 4);
    memset(dst, 0, (size_t)words * sizeof(uint32_t));
    memcpy(dst, text, bytes);
    return words;
}

static void spv_begin(SpvBld *bld)
{
    memset(bld, 0, sizeof(*bld));
    spv_need(bld, 5);
    bld->count = 5;
    bld->next_id = 1;
}

static int spv_finish(SpvBld *bld, UcadSpirv *out)
{
    if (bld->failed || !bld->words) {
        free(bld->words);
        return 0;
    }
    bld->words[0] = 0x07230203u;
    /* SPIR-V 1.3: storage buffers use the StorageBuffer class. Vulkan 1.1+. */
    bld->words[1] = 0x00010300u;
    bld->words[2] = 0;
    bld->words[3] = bld->next_id;
    bld->words[4] = 0;
    out->words = bld->words;
    out->count = bld->count;
    return 1;
}

static void spv_import_and_model(SpvBld *bld, uint32_t ext)
{
    uint32_t str[8];
    int nwords = spv_string_words("GLSL.std.450", str);
    spv_need(bld, 2 + nwords);
    if (bld->failed) {
        return;
    }
    bld->words[bld->count++] = ((uint32_t)(nwords + 2) << 16) | SPV_EXT_IMPORT;
    bld->words[bld->count++] = ext;
    memcpy(bld->words + bld->count, str, (size_t)nwords * sizeof(uint32_t));
    bld->count += nwords;
    spv_op(bld, SPV_MEMORY_MODEL, 2, 0u, 1u);
}

static void spv_entry(SpvBld *bld, uint32_t model, uint32_t main, const uint32_t *iface, int niface)
{
    uint32_t str[4];
    int nwords = spv_string_words("main", str);
    int nops = 2 + nwords + niface;
    spv_need(bld, 1 + nops);
    if (bld->failed) {
        return;
    }
    bld->words[bld->count++] = ((uint32_t)(nops + 1) << 16) | SPV_ENTRY;
    bld->words[bld->count++] = model;
    bld->words[bld->count++] = main;
    memcpy(bld->words + bld->count, str, (size_t)nwords * sizeof(uint32_t));
    bld->count += nwords;
    for (int i = 0; i < niface; i++) {
        bld->words[bld->count++] = iface[i];
    }
}

typedef struct SpvTypes {
    uint32_t vvoid;
    uint32_t fn;
    uint32_t bool_t;
    uint32_t u32;
    uint32_t f32;
    uint32_t v2;
    uint32_t v4;
    uint32_t u0;
    uint32_t u1;
    uint32_t u2;
    uint32_t u3;
    uint32_t u4;
    uint32_t u5;
    uint32_t f0;
    uint32_t f1;
    uint32_t f2;
} SpvTypes;

static void spv_types(SpvBld *bld, SpvTypes *t)
{
    t->vvoid = spv_r(bld, SPV_TYPE_VOID, spv_id(bld), 0);
    t->fn = spv_r(bld, SPV_TYPE_FUNCTION, spv_id(bld), 1, t->vvoid);
    t->bool_t = spv_r(bld, SPV_TYPE_BOOL, spv_id(bld), 0);
    t->u32 = spv_r(bld, SPV_TYPE_INT, spv_id(bld), 2, 32u, 0u);
    t->f32 = spv_r(bld, SPV_TYPE_FLOAT, spv_id(bld), 1, 32u);
    t->v2 = spv_r(bld, SPV_TYPE_VECTOR, spv_id(bld), 2, t->f32, 2u);
    t->v4 = spv_r(bld, SPV_TYPE_VECTOR, spv_id(bld), 2, t->f32, 4u);
    t->u0 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 0u);
    t->u1 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 1u);
    t->u2 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 2u);
    t->u3 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 3u);
    t->u4 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 4u);
    t->u5 = spv_tr(bld, SPV_CONSTANT, t->u32, spv_id(bld), 1, 5u);
    t->f0 = spv_tr(bld, SPV_CONSTANT, t->f32, spv_id(bld), 1, 0u);
    t->f1 = spv_tr(bld, SPV_CONSTANT, t->f32, spv_id(bld), 1, 0x3f800000u);
    t->f2 = spv_tr(bld, SPV_CONSTANT, t->f32, spv_id(bld), 1, 0x40000000u);
}

static uint32_t spv_ptr(SpvBld *bld, uint32_t storage, uint32_t type)
{
    return spv_r(bld, SPV_TYPE_POINTER, spv_id(bld), 2, storage, type);
}

static void spv_store_ndc(SpvBld *bld, const SpvTypes *t, uint32_t px, uint32_t py,
                          uint32_t fb, uint32_t pos_ptr)
{
    uint32_t fbx = spv_tr(bld, SPV_EXTRACT, t->f32, spv_id(bld), 2, fb, 0u);
    uint32_t fby = spv_tr(bld, SPV_EXTRACT, t->f32, spv_id(bld), 2, fb, 1u);
    uint32_t ysign = spv_tr(bld, SPV_EXTRACT, t->f32, spv_id(bld), 2, fb, 2u);
    uint32_t xdiv = spv_tr(bld, SPV_FDIV, t->f32, spv_id(bld), 2, px, fbx);
    uint32_t ydiv = spv_tr(bld, SPV_FDIV, t->f32, spv_id(bld), 2, py, fby);
    uint32_t xmul = spv_tr(bld, SPV_FMUL, t->f32, spv_id(bld), 2, xdiv, t->f2);
    uint32_t ymul = spv_tr(bld, SPV_FMUL, t->f32, spv_id(bld), 2, ydiv, t->f2);
    uint32_t ndcx = spv_tr(bld, SPV_FSUB, t->f32, spv_id(bld), 2, xmul, t->f1);
    uint32_t one_minus = spv_tr(bld, SPV_FSUB, t->f32, spv_id(bld), 2, t->f1, ymul);
    uint32_t ndcy = spv_tr(bld, SPV_FMUL, t->f32, spv_id(bld), 2, ysign, one_minus);
    uint32_t ndc = spv_tr(bld, SPV_CONSTRUCT, t->v4, spv_id(bld), 4, ndcx, ndcy, t->f0, t->f1);
    spv_op(bld, SPV_STORE, 2, pos_ptr, ndc);
}

static uint32_t spv_corner(SpvBld *bld, const SpvTypes *t, uint32_t vertex)
{
    uint32_t e1 = spv_tr(bld, SPV_IEQUAL, t->bool_t, spv_id(bld), 2, vertex, t->u1);
    uint32_t e3 = spv_tr(bld, SPV_IEQUAL, t->bool_t, spv_id(bld), 2, vertex, t->u3);
    uint32_t e4 = spv_tr(bld, SPV_IEQUAL, t->bool_t, spv_id(bld), 2, vertex, t->u4);
    uint32_t e2 = spv_tr(bld, SPV_IEQUAL, t->bool_t, spv_id(bld), 2, vertex, t->u2);
    uint32_t e5 = spv_tr(bld, SPV_IEQUAL, t->bool_t, spv_id(bld), 2, vertex, t->u5);
    uint32_t x_or = spv_tr(bld, SPV_LOGICAL_OR, t->bool_t, spv_id(bld), 2, e1, e3);
    uint32_t x_on = spv_tr(bld, SPV_LOGICAL_OR, t->bool_t, spv_id(bld), 2, x_or, e4);
    uint32_t y_or = spv_tr(bld, SPV_LOGICAL_OR, t->bool_t, spv_id(bld), 2, e2, e4);
    uint32_t y_on = spv_tr(bld, SPV_LOGICAL_OR, t->bool_t, spv_id(bld), 2, y_or, e5);
    uint32_t cx = spv_tr(bld, SPV_SELECT, t->f32, spv_id(bld), 3, x_on, t->f1, t->f0);
    uint32_t cy = spv_tr(bld, SPV_SELECT, t->f32, spv_id(bld), 3, y_on, t->f1, t->f0);
    return spv_tr(bld, SPV_CONSTRUCT, t->v2, spv_id(bld), 2, cx, cy);
}

static int spv_open_shader(SpvBld *bld, uint32_t model, uint32_t main, const uint32_t *iface, int niface,
                           int fragment, uint32_t import_id, uint32_t next_id)
{
    spv_begin(bld);
    bld->next_id = next_id;
    spv_op(bld, SPV_CAPABILITY, 1, 1u);
    spv_import_and_model(bld, import_id);
    spv_entry(bld, model, main, iface, niface);
    if (fragment) {
        spv_op(bld, SPV_EXEC_MODE, 2, main, 7u);
    }
    return !bld->failed;
}

int ucad_spirv_quad_vs(UcadSpirv *out)
{
    SpvBld bld;
    uint32_t main = 1, pos = 2, col = 3, uv = 4, vid = 5, iid = 6, pc = 7, buf = 8;
    uint32_t iface[5] = {pos, col, uv, vid, iid};
    /* 9 is the GLSL import. Struct ids are reserved so their decorations stay
     * in the annotation section, ahead of the type instructions. */
    if (!spv_open_shader(&bld, 0u, main, iface, 5, 0, 9u, 10u)) {
        free(bld.words);
        return 0;
    }
    uint32_t quad = spv_id(&bld);
    uint32_t array = spv_id(&bld);
    uint32_t block = spv_id(&bld);
    uint32_t pc_struct = spv_id(&bld);

    spv_op(&bld, SPV_DECORATE, 3, pos, 11u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, col, 30u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, uv, 30u, 1u);
    spv_op(&bld, SPV_DECORATE, 3, vid, 11u, 5u);
    spv_op(&bld, SPV_DECORATE, 3, iid, 11u, 6u);
    spv_op(&bld, SPV_DECORATE, 3, buf, 34u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, buf, 33u, 0u);
    spv_op(&bld, SPV_DECORATE, 2, buf, 24u);
    spv_op(&bld, SPV_DECORATE, 2, block, 2u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, block, 0u, 35u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, array, 6u, 64u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, quad, 0u, 35u, 0u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, quad, 1u, 35u, 16u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, quad, 2u, 35u, 32u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, quad, 3u, 35u, 48u);
    spv_op(&bld, SPV_DECORATE, 2, pc_struct, 2u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, pc_struct, 0u, 35u, 0u);

    SpvTypes t;
    spv_types(&bld, &t);
    spv_r(&bld, SPV_TYPE_STRUCT, quad, 4, t.v4, t.v4, t.v4, t.v4);
    spv_r(&bld, SPV_TYPE_RUNTIME_ARRAY, array, 1, quad);
    spv_r(&bld, SPV_TYPE_STRUCT, block, 1, array);
    spv_r(&bld, SPV_TYPE_STRUCT, pc_struct, 1, t.v4);

    uint32_t p_out_v4 = spv_ptr(&bld, 3u, t.v4);
    uint32_t p_out_v2 = spv_ptr(&bld, 3u, t.v2);
    uint32_t p_in_u = spv_ptr(&bld, 1u, t.u32);
    uint32_t p_pc = spv_ptr(&bld, 9u, pc_struct);
    uint32_t p_block = spv_ptr(&bld, 12u, block);
    uint32_t p_v4_pc = spv_ptr(&bld, 9u, t.v4);
    uint32_t p_quad = spv_ptr(&bld, 12u, quad);

    spv_tr(&bld, SPV_VARIABLE, p_out_v4, pos, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_out_v4, col, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_out_v2, uv, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_in_u, vid, 1, 1u);
    spv_tr(&bld, SPV_VARIABLE, p_in_u, iid, 1, 1u);
    spv_tr(&bld, SPV_VARIABLE, p_pc, pc, 1, 9u);
    spv_tr(&bld, SPV_VARIABLE, p_block, buf, 1, 12u);

    spv_tr(&bld, SPV_FUNCTION, t.vvoid, main, 2, 0u, t.fn);
    spv_r(&bld, SPV_LABEL, spv_id(&bld), 0);

    uint32_t vertex = spv_tr(&bld, SPV_LOAD, t.u32, spv_id(&bld), 1, vid);
    uint32_t instance = spv_tr(&bld, SPV_LOAD, t.u32, spv_id(&bld), 1, iid);
    uint32_t pc_ptr = spv_tr(&bld, SPV_ACCESS, p_v4_pc, spv_id(&bld), 2, pc, t.u0);
    uint32_t fb = spv_tr(&bld, SPV_LOAD, t.v4, spv_id(&bld), 1, pc_ptr);
    uint32_t quad_ptr = spv_tr(&bld, SPV_ACCESS, p_quad, spv_id(&bld), 3, buf, t.u0, instance);
    uint32_t quad_v = spv_tr(&bld, SPV_LOAD, quad, spv_id(&bld), 1, quad_ptr);
    uint32_t box = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, quad_v, 0u);
    uint32_t uv_rect = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, quad_v, 1u);
    uint32_t color = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, quad_v, 2u);
    uint32_t edges = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, quad_v, 3u);
    uint32_t corner = spv_corner(&bld, &t, vertex);
    uint32_t box_xy = spv_tr(&bld, SPV_SHUFFLE, t.v2, spv_id(&bld), 4, box, box, 0u, 1u);
    uint32_t right = spv_tr(&bld, SPV_SHUFFLE, t.v2, spv_id(&bld), 4, edges, edges, 0u, 1u);
    uint32_t down = spv_tr(&bld, SPV_SHUFFLE, t.v2, spv_id(&bld), 4, edges, edges, 2u, 3u);
    uint32_t cx = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, corner, 0u);
    uint32_t cy = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, corner, 1u);
    uint32_t cx2 = spv_tr(&bld, SPV_CONSTRUCT, t.v2, spv_id(&bld), 2, cx, cx);
    uint32_t cy2 = spv_tr(&bld, SPV_CONSTRUCT, t.v2, spv_id(&bld), 2, cy, cy);
    uint32_t along = spv_tr(&bld, SPV_FMUL, t.v2, spv_id(&bld), 2, right, cx2);
    uint32_t across = spv_tr(&bld, SPV_FMUL, t.v2, spv_id(&bld), 2, down, cy2);
    uint32_t offset = spv_tr(&bld, SPV_FADD, t.v2, spv_id(&bld), 2, along, across);
    uint32_t point = spv_tr(&bld, SPV_FADD, t.v2, spv_id(&bld), 2, box_xy, offset);
    uint32_t px = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, point, 0u);
    uint32_t py = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, point, 1u);
    spv_store_ndc(&bld, &t, px, py, fb, pos);

    uint32_t u0 = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, uv_rect, 0u);
    uint32_t v0 = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, uv_rect, 1u);
    uint32_t u1 = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, uv_rect, 2u);
    uint32_t v1 = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, uv_rect, 3u);
    uint32_t du = spv_tr(&bld, SPV_FSUB, t.f32, spv_id(&bld), 2, u1, u0);
    uint32_t dv = spv_tr(&bld, SPV_FSUB, t.f32, spv_id(&bld), 2, v1, v0);
    uint32_t ud = spv_tr(&bld, SPV_FMUL, t.f32, spv_id(&bld), 2, cx, du);
    uint32_t vd = spv_tr(&bld, SPV_FMUL, t.f32, spv_id(&bld), 2, cy, dv);
    uint32_t u = spv_tr(&bld, SPV_FADD, t.f32, spv_id(&bld), 2, u0, ud);
    uint32_t v = spv_tr(&bld, SPV_FADD, t.f32, spv_id(&bld), 2, v0, vd);
    uint32_t uv_out = spv_tr(&bld, SPV_CONSTRUCT, t.v2, spv_id(&bld), 2, u, v);
    spv_op(&bld, SPV_STORE, 2, col, color);
    spv_op(&bld, SPV_STORE, 2, uv, uv_out);
    spv_op(&bld, SPV_RETURN, 0);
    spv_op(&bld, SPV_FUNCTION_END, 0);
    return spv_finish(&bld, out);
}

int ucad_spirv_line_vs(UcadSpirv *out)
{
    SpvBld bld;
    uint32_t main = 1, pos = 2, col = 3, vid = 4, pc = 5, buf = 6;
    uint32_t iface[3] = {pos, col, vid};
    if (!spv_open_shader(&bld, 0u, main, iface, 3, 0, 7u, 8u)) {
        free(bld.words);
        return 0;
    }
    uint32_t vert = spv_id(&bld);
    uint32_t array = spv_id(&bld);
    uint32_t block = spv_id(&bld);
    uint32_t pc_struct = spv_id(&bld);
    spv_op(&bld, SPV_DECORATE, 3, pos, 11u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, col, 30u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, vid, 11u, 5u);
    spv_op(&bld, SPV_DECORATE, 3, buf, 34u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, buf, 33u, 0u);
    spv_op(&bld, SPV_DECORATE, 2, buf, 24u);
    spv_op(&bld, SPV_DECORATE, 2, block, 2u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, block, 0u, 35u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, array, 6u, 32u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, vert, 0u, 35u, 0u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, vert, 1u, 35u, 16u);
    spv_op(&bld, SPV_DECORATE, 2, pc_struct, 2u);
    spv_op(&bld, SPV_MEMBER_DECORATE, 4, pc_struct, 0u, 35u, 0u);

    SpvTypes t;
    spv_types(&bld, &t);
    spv_r(&bld, SPV_TYPE_STRUCT, vert, 2, t.v4, t.v4);
    spv_r(&bld, SPV_TYPE_RUNTIME_ARRAY, array, 1, vert);
    spv_r(&bld, SPV_TYPE_STRUCT, block, 1, array);
    spv_r(&bld, SPV_TYPE_STRUCT, pc_struct, 1, t.v4);

    uint32_t p_out_v4 = spv_ptr(&bld, 3u, t.v4);
    uint32_t p_in_u = spv_ptr(&bld, 1u, t.u32);
    uint32_t p_pc = spv_ptr(&bld, 9u, pc_struct);
    uint32_t p_block = spv_ptr(&bld, 12u, block);
    uint32_t p_v4_pc = spv_ptr(&bld, 9u, t.v4);
    uint32_t p_vert = spv_ptr(&bld, 12u, vert);
    spv_tr(&bld, SPV_VARIABLE, p_out_v4, pos, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_out_v4, col, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_in_u, vid, 1, 1u);
    spv_tr(&bld, SPV_VARIABLE, p_pc, pc, 1, 9u);
    spv_tr(&bld, SPV_VARIABLE, p_block, buf, 1, 12u);

    spv_tr(&bld, SPV_FUNCTION, t.vvoid, main, 2, 0u, t.fn);
    spv_r(&bld, SPV_LABEL, spv_id(&bld), 0);
    uint32_t vertex = spv_tr(&bld, SPV_LOAD, t.u32, spv_id(&bld), 1, vid);
    uint32_t pc_ptr = spv_tr(&bld, SPV_ACCESS, p_v4_pc, spv_id(&bld), 2, pc, t.u0);
    uint32_t fb = spv_tr(&bld, SPV_LOAD, t.v4, spv_id(&bld), 1, pc_ptr);
    uint32_t vert_ptr = spv_tr(&bld, SPV_ACCESS, p_vert, spv_id(&bld), 3, buf, t.u0, vertex);
    uint32_t vert_v = spv_tr(&bld, SPV_LOAD, vert, spv_id(&bld), 1, vert_ptr);
    uint32_t xy = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, vert_v, 0u);
    uint32_t color = spv_tr(&bld, SPV_EXTRACT, t.v4, spv_id(&bld), 2, vert_v, 1u);
    uint32_t px = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, xy, 0u);
    uint32_t py = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, xy, 1u);
    spv_store_ndc(&bld, &t, px, py, fb, pos);
    spv_op(&bld, SPV_STORE, 2, col, color);
    spv_op(&bld, SPV_RETURN, 0);
    spv_op(&bld, SPV_FUNCTION_END, 0);
    return spv_finish(&bld, out);
}

static int spv_fragment(UcadSpirv *out, int sample_font)
{
    SpvBld bld;
    uint32_t main = 1, out_col = 2, in_col = 3, in_uv = 4, font = 5;
    uint32_t iface[3];
    int niface = 2;
    iface[0] = out_col;
    iface[1] = in_col;
    if (sample_font) {
        iface[2] = in_uv;
        niface = 3;
    }
    uint32_t import = sample_font ? 6u : 4u;
    uint32_t next = sample_font ? 7u : 5u;
    if (!spv_open_shader(&bld, 4u, main, iface, niface, 1, import, next)) {
        free(bld.words);
        return 0;
    }
    spv_op(&bld, SPV_DECORATE, 3, out_col, 30u, 0u);
    spv_op(&bld, SPV_DECORATE, 3, in_col, 30u, 0u);
    if (sample_font) {
        spv_op(&bld, SPV_DECORATE, 3, in_uv, 30u, 1u);
        spv_op(&bld, SPV_DECORATE, 3, font, 34u, 0u);
        spv_op(&bld, SPV_DECORATE, 3, font, 33u, 1u);
    }

    SpvTypes t;
    spv_types(&bld, &t);
    uint32_t p_out = spv_ptr(&bld, 3u, t.v4);
    uint32_t p_in = spv_ptr(&bld, 1u, t.v4);
    uint32_t p_uv = 0;
    uint32_t p_font = 0;
    uint32_t sampled = 0;
    if (sample_font) {
        p_uv = spv_ptr(&bld, 1u, t.v2);
        uint32_t image = spv_r(&bld, SPV_TYPE_IMAGE, spv_id(&bld), 7,
                               t.f32, 1u, 0u, 0u, 0u, 1u, 0u);
        sampled = spv_r(&bld, SPV_TYPE_SAMPLED, spv_id(&bld), 1, image);
        p_font = spv_ptr(&bld, 0u, sampled);
    }
    spv_tr(&bld, SPV_VARIABLE, p_out, out_col, 1, 3u);
    spv_tr(&bld, SPV_VARIABLE, p_in, in_col, 1, 1u);
    if (sample_font) {
        spv_tr(&bld, SPV_VARIABLE, p_uv, in_uv, 1, 1u);
        spv_tr(&bld, SPV_VARIABLE, p_font, font, 1, 0u);
    }

    spv_tr(&bld, SPV_FUNCTION, t.vvoid, main, 2, 0u, t.fn);
    spv_r(&bld, SPV_LABEL, spv_id(&bld), 0);
    uint32_t color = spv_tr(&bld, SPV_LOAD, t.v4, spv_id(&bld), 1, in_col);
    if (!sample_font) {
        spv_op(&bld, SPV_STORE, 2, out_col, color);
    } else {
        uint32_t uv = spv_tr(&bld, SPV_LOAD, t.v2, spv_id(&bld), 1, in_uv);
        uint32_t image = spv_tr(&bld, SPV_LOAD, sampled, spv_id(&bld), 1, font);
        uint32_t texel = spv_tr(&bld, SPV_SAMPLE, t.v4, spv_id(&bld), 2, image, uv);
        uint32_t cr = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, color, 0u);
        uint32_t cg = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, color, 1u);
        uint32_t cb = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, color, 2u);
        uint32_t ca = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, color, 3u);
        uint32_t ta = spv_tr(&bld, SPV_EXTRACT, t.f32, spv_id(&bld), 2, texel, 0u);
        uint32_t alpha = spv_tr(&bld, SPV_FMUL, t.f32, spv_id(&bld), 2, ca, ta);
        uint32_t outv = spv_tr(&bld, SPV_CONSTRUCT, t.v4, spv_id(&bld), 4, cr, cg, cb, alpha);
        spv_op(&bld, SPV_STORE, 2, out_col, outv);
    }
    spv_op(&bld, SPV_RETURN, 0);
    spv_op(&bld, SPV_FUNCTION_END, 0);
    return spv_finish(&bld, out);
}

int ucad_spirv_solid_fs(UcadSpirv *out)
{
    return spv_fragment(out, 0);
}

int ucad_spirv_glyph_fs(UcadSpirv *out)
{
    return spv_fragment(out, 1);
}

void ucad_spirv_free(UcadSpirv *module)
{
    if (!module) {
        return;
    }
    free(module->words);
    module->words = NULL;
    module->count = 0;
}

int ucad_spirv_valid(const UcadSpirv *module)
{
    if (!module || !module->words || module->count < 5) {
        return 0;
    }
    const uint32_t *words = module->words;
    if (words[0] != 0x07230203u || words[1] != 0x00010300u || words[3] < 2u) {
        return 0;
    }
    int index = 5;
    while (index < module->count) {
        uint32_t width = words[index] >> 16;
        if (width == 0 || index + (int)width > module->count) {
            return 0;
        }
        index += (int)width;
    }
    return index == module->count;
}
