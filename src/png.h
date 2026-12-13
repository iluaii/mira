#ifndef MIRA_PNG_H
#define MIRA_PNG_H

#include <stdint.h>

/* Writes 8-bit RGBA; flip = rows are bottom-up, as glReadPixels returns them. */
int png_write_rgba(const char *path, const uint8_t *rgba, int w, int h, int flip);

#endif
