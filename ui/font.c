#include "font.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ASCII_COUNT = 128, FONT_SIZES = 2 };

static FT_Library library;
static FT_Face face;
static struct font_size {
    int pixels;
    bool loaded[ASCII_COUNT];
    OrbitGlyph glyphs[ASCII_COUNT];
} sizes[FONT_SIZES];

static void clear_size(struct font_size *size)
{
    for (int i = 0; i < ASCII_COUNT; i++) free(size->glyphs[i].coverage);
    memset(size, 0, sizeof *size);
}

bool orbit_font_open(void)
{
    const char *path = getenv("ORBIT_FONT");
    if (!path || !*path) {
#ifdef __APPLE__
        path = "/System/Library/Fonts/Menlo.ttc";
#else
        path = "/usr/share/orbit/DejaVuSansMono.ttf";
#endif
    }
    if (FT_Init_FreeType(&library) == 0 && FT_New_Face(library, path, 0, &face) == 0)
        return true;
    fprintf(stderr, "Could not load Orbit font: %s\n", path);
    orbit_font_close();
    return false;
}

void orbit_font_close(void)
{
    for (int i = 0; i < FONT_SIZES; i++) clear_size(&sizes[i]);
    if (face) FT_Done_Face(face);
    if (library) FT_Done_FreeType(library);
    face = NULL;
    library = NULL;
}

const OrbitGlyph *orbit_font_glyph(unsigned character, int scale, int pixels)
{
    if (!face || scale < 1 || scale > FONT_SIZES) return NULL;
    if (character >= ASCII_COUNT) character = '?';
    struct font_size *size = &sizes[scale - 1];
    if (size->pixels != pixels) {
        clear_size(size);
        size->pixels = pixels;
    }
    OrbitGlyph *result = &size->glyphs[character];
    if (size->loaded[character]) return result;
    size->loaded[character] = true;
    if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)pixels) != 0 ||
        FT_Load_Char(face, character, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0)
        return result;
    FT_GlyphSlot glyph = face->glyph;
    FT_Bitmap *bitmap = &glyph->bitmap;
    if (!bitmap->width || !bitmap->rows || bitmap->pixel_mode != FT_PIXEL_MODE_GRAY)
        return result;
    size_t width = bitmap->width;
    uint8_t *coverage = malloc(width * bitmap->rows);
    if (!coverage) return result;
    for (unsigned y = 0; y < bitmap->rows; y++)
        memcpy(coverage + y * width, bitmap->buffer + (ptrdiff_t)y * bitmap->pitch, width);
    *result = (OrbitGlyph){coverage, (int)width, (int)bitmap->rows, glyph->bitmap_left, glyph->bitmap_top};
    return result;
}
