#include "ucad.h"

#include <stdlib.h>
#include <string.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-qual"
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wpedantic"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "third_party/ibm_plex_sans_regular.h"

/* The shell still lays out a line as 8 * scale pixels. The atlas is baked at
 * UCAD_FONT_PX with 2x2 oversampling, then drawn back into that line box. */
enum {
    UCAD_FONT_PX = 32,
    UCAD_ATLAS_W = 1024,
    UCAD_ATLAS_H = 1024,
    UCAD_FONT_FIRST = 32,
    UCAD_FONT_COUNT = 95
};

static stbtt_packedchar g_chars[UCAD_FONT_COUNT];
static float g_ascent;
static int g_atlas_w;
static int g_atlas_h;
static int g_ready;

static float line_to_bake(float scale)
{
    return (8.0f * scale) / (float)UCAD_FONT_PX;
}

static int pack_atlas(uint8_t *atlas, int oversample)
{
    stbtt_pack_context pack;
    if (!stbtt_PackBegin(&pack, atlas, UCAD_ATLAS_W, UCAD_ATLAS_H, 0, 1, NULL)) {
        return 0;
    }
    stbtt_PackSetOversampling(&pack, (unsigned)oversample, (unsigned)oversample);
    int packed = stbtt_PackFontRange(&pack, ucad_ibm_plex_sans_regular, 0, (float)UCAD_FONT_PX,
                                     UCAD_FONT_FIRST, UCAD_FONT_COUNT, g_chars);
    stbtt_PackEnd(&pack);
    return packed;
}

static void drop_empty_glyphs(const uint8_t *atlas)
{
    for (int i = 0; i < UCAD_FONT_COUNT; i++) {
        int x0 = g_chars[i].x0;
        int y0 = g_chars[i].y0;
        int x1 = g_chars[i].x1;
        int y1 = g_chars[i].y1;
        int ink = 0;
        for (int y = y0; y < y1 && !ink; y++) {
            const uint8_t *row = atlas + (size_t)y * (size_t)UCAD_ATLAS_W;
            for (int x = x0; x < x1; x++) {
                if (row[x] != 0) {
                    ink = 1;
                    break;
                }
            }
        }
        if (!ink) {
            g_chars[i].xoff2 = g_chars[i].xoff;
            g_chars[i].yoff2 = g_chars[i].yoff;
        }
    }
}

static int bake_font(uint8_t **pixels)
{
    uint8_t *atlas = calloc((size_t)UCAD_ATLAS_W * (size_t)UCAD_ATLAS_H, 1);
    if (!atlas) {
        return 0;
    }
    int packed = pack_atlas(atlas, 2);
    if (!packed) {
        memset(atlas, 0, (size_t)UCAD_ATLAS_W * (size_t)UCAD_ATLAS_H);
        packed = pack_atlas(atlas, 1);
    }
    if (!packed) {
        free(atlas);
        return 0;
    }
    drop_empty_glyphs(atlas);
    float descent = 0.0f;
    float gap = 0.0f;
    stbtt_GetScaledFontVMetrics(ucad_ibm_plex_sans_regular, 0, (float)UCAD_FONT_PX, &g_ascent, &descent,
                                &gap);
    g_atlas_w = UCAD_ATLAS_W;
    g_atlas_h = UCAD_ATLAS_H;
    g_ready = 1;
    *pixels = atlas;
    return 1;
}

static int ensure_font(void)
{
    if (g_ready) {
        return 1;
    }
    uint8_t *pixels = NULL;
    if (!bake_font(&pixels)) {
        return 0;
    }
    free(pixels);
    return 1;
}

int ucad_font_atlas(uint8_t **pixels, int *width, int *height)
{
    if (!pixels || !width || !height) {
        return 0;
    }
    if (!bake_font(pixels)) {
        return 0;
    }
    *width = g_atlas_w;
    *height = g_atlas_h;
    return 1;
}

void ucad_font_atlas_free(uint8_t *pixels)
{
    free(pixels);
}

static int glyph_index(unsigned char ch)
{
    if (ch < UCAD_FONT_FIRST || ch > 126) {
        ch = '?';
    }
    return (int)ch - UCAD_FONT_FIRST;
}

float ucad_text_width(const char *text, float scale)
{
    if (!text || scale <= 0.0f || !ensure_font()) {
        return 0.0f;
    }
    float draw = line_to_bake(scale);
    float width = 0.0f;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        width += g_chars[glyph_index(*p)].xadvance * draw;
    }
    return width;
}

float ucad_text_width_span(const char *text, int length, float scale)
{
    if (!text || length <= 0 || scale <= 0.0f || !ensure_font()) {
        return 0.0f;
    }
    float draw = line_to_bake(scale);
    float width = 0.0f;
    int seen = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p && seen < length; p++, seen++) {
        if (*p == '\n' || *p == '\r') {
            continue;
        }
        width += g_chars[glyph_index(*p)].xadvance * draw;
    }
    return width;
}

int ucad_text_glyphs(UcadGlyph *out, int cap, float x, float y, float scale, UcadColor color,
                     const char *text)
{
    if (!out || !text || cap <= 0 || scale <= 0.0f || !ensure_font()) {
        return 0;
    }
    float draw = line_to_bake(scale);
    float baseline = y + g_ascent * draw;
    float pen = x;
    int count = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        int index = glyph_index(*p);
        float xpos = 0.0f;
        float ypos = 0.0f;
        stbtt_aligned_quad quad;
        stbtt_GetPackedQuad(g_chars, g_atlas_w, g_atlas_h, index, &xpos, &ypos, &quad, 0);
        float gw = quad.x1 - quad.x0;
        float gh = quad.y1 - quad.y0;
        if (count < cap && gw > 0.01f && gh > 0.01f) {
            float texel_w = (quad.s1 - quad.s0) * (float)g_atlas_w;
            float texel_h = (quad.t1 - quad.t0) * (float)g_atlas_h;
            if (texel_w >= 2.0f && texel_h >= 2.0f) {
                float du = 0.5f / (float)g_atlas_w;
                float dv = 0.5f / (float)g_atlas_h;
                quad.s0 += du;
                quad.t0 += dv;
                quad.s1 -= du;
                quad.t1 -= dv;
            }
            UcadGlyph glyph;
            glyph.x = pen + quad.x0 * draw;
            glyph.y = baseline + quad.y0 * draw;
            glyph.w = gw * draw;
            glyph.h = gh * draw;
            glyph.u0 = quad.s0;
            glyph.v0 = quad.t0;
            glyph.u1 = quad.s1;
            glyph.v1 = quad.t1;
            glyph.angle = 0.0f;
            glyph.shear = 0.0f;
            glyph.color = color;
            out[count++] = glyph;
        }
        pen += xpos * draw;
    }
    return count;
}
