#ifndef ORBIT_FONT_H
#define ORBIT_FONT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct OrbitGlyph {
    uint8_t *coverage;
    int width, height, left, top;
} OrbitGlyph;

bool orbit_font_open(void);
void orbit_font_close(void);
const OrbitGlyph *orbit_font_glyph(unsigned character, int scale, int pixels);

#endif
