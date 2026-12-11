#include "ucad.h"

#include <stdlib.h>
#include <string.h>

#include "font8x8_basic.h"

enum { UCAD_ATLAS_W = 128, UCAD_ATLAS_H = 64 };

int ucad_font_atlas(uint8_t **pixels, int *width, int *height)
{
    uint8_t *atlas = calloc((size_t)UCAD_ATLAS_W * (size_t)UCAD_ATLAS_H, 1);
    if (!atlas) {
        return 0;
    }
    for (int ch = 0; ch < 128; ch++) {
        int col = ch % 16;
        int row = ch / 16;
        for (int y = 0; y < 8; y++) {
            unsigned char bits = font8x8_basic[ch][y];
            for (int x = 0; x < 8; x++) {
                if ((bits >> x) & 1) {
                    atlas[(row * 8 + y) * UCAD_ATLAS_W + col * 8 + x] = 255;
                }
            }
        }
    }
    *pixels = atlas;
    *width = UCAD_ATLAS_W;
    *height = UCAD_ATLAS_H;
    return 1;
}

void ucad_font_atlas_free(uint8_t *pixels)
{
    free(pixels);
}

float ucad_text_width(const char *text, float scale)
{
    if (!text || scale <= 0.0f) {
        return 0.0f;
    }
    return (float)strlen(text) * 8.0f * scale;
}

int ucad_text_glyphs(UcadGlyph *out, int cap, float x, float y, float scale,
                     UcadColor color, const char *text)
{
    if (!out || !text || cap <= 0 || scale <= 0.0f) {
        return 0;
    }
    int count = 0;
    float pen = x;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (count >= cap) {
            break;
        }
        unsigned char ch = *p;
        if (ch > 127) {
            ch = '?';
        }
        int col = ch % 16;
        int row = ch / 16;
        UcadGlyph glyph;
        glyph.x = pen;
        glyph.y = y;
        glyph.w = 8.0f * scale;
        glyph.h = 8.0f * scale;
        glyph.u0 = ((float)col * 8.0f + 0.01f) / (float)UCAD_ATLAS_W;
        glyph.v0 = ((float)row * 8.0f + 0.01f) / (float)UCAD_ATLAS_H;
        glyph.u1 = ((float)(col + 1) * 8.0f - 0.01f) / (float)UCAD_ATLAS_W;
        glyph.v1 = ((float)(row + 1) * 8.0f - 0.01f) / (float)UCAD_ATLAS_H;
        glyph.color = color;
        out[count++] = glyph;
        pen += glyph.w;
    }
    return count;
}
