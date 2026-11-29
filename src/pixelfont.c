// Pixel-exact TTF loading for pixel fonts.
//
// raylib's LoadFontEx() sizes glyphs by (ascent - descent), which for most pixel
// fonts does not line up with the font's pixel grid, giving uneven/blurry glyphs.
// Here glyphs are rasterized at `em_px` pixels per em (16 for TinyUnicode, whose
// outlines sit on a 1024/16 = 64-unit grid), so every font pixel is exactly one
// texel, and then thresholded to hard on/off pixels.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "pixelfont.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "external/stb_truetype.h"   // ships with raylib's sources
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

Font LoadPixelFontFromMemory(const unsigned char *data, int size, int em_px, const int *codepoints, int count)
{
    Font font = { 0 };
    (void)size;
    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, data, stbtt_GetFontOffsetForIndex(data, 0))) return font;

    float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)em_px);
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
    int baseline = (int)floorf(ascent * scale);

    GlyphInfo *glyphs = (GlyphInfo *)calloc((size_t)count, sizeof(GlyphInfo));
    if (!glyphs) return font;

    for (int i = 0; i < count; i++) {
        int cp = codepoints[i];
        GlyphInfo *g = &glyphs[i];
        g->value = cp;
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
        g->advanceX = (int)lroundf(adv * scale);

        int w = 0, h = 0, xoff = 0, yoff = 0;
        unsigned char *bmp = NULL;
        if (stbtt_FindGlyphIndex(&info, cp) != 0 && cp != ' ')
            bmp = stbtt_GetCodepointBitmap(&info, scale, scale, cp, &w, &h, &xoff, &yoff);

        if (!bmp || w <= 0 || h <= 0) {
            if (bmp) stbtt_FreeBitmap(bmp, NULL);
            w = h = 1;
            xoff = 0;
            yoff = -baseline;
            g->image.data = calloc(1, 1);
        } else {
            unsigned char *px = (unsigned char *)malloc((size_t)w * h);
            for (int k = 0; k < w * h; k++) px[k] = bmp[k] >= 110 ? 255 : 0;
            stbtt_FreeBitmap(bmp, NULL);
            g->image.data = px;
        }
        g->image.width = w;
        g->image.height = h;
        g->image.mipmaps = 1;
        g->image.format = PIXELFORMAT_UNCOMPRESSED_GRAYSCALE;
        g->offsetX = xoff;
        g->offsetY = baseline + yoff;
    }

    Rectangle *recs = NULL;
    Image atlas = GenImageFontAtlas(glyphs, &recs, count, em_px, 2, 0);
    font.baseSize = em_px;
    font.glyphCount = count;
    font.glyphPadding = 2;
    font.glyphs = glyphs;
    font.recs = recs;
    font.texture = LoadTextureFromImage(atlas);
    UnloadImage(atlas);
    SetTextureFilter(font.texture, TEXTURE_FILTER_POINT);
    return font;
}
