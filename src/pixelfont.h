#ifndef PIXELFONT_H
#define PIXELFONT_H

#include "raylib.h"

// Loads a TTF pixel font so that one font pixel maps to exactly one texel.
// em_px = the font's design pixels per em (16 for TinyUnicode).
// Draw it at multiples of em_px for crisp results.
Font LoadPixelFontFromMemory(const unsigned char *data, int size, int em_px, const int *codepoints, int count);

#endif
