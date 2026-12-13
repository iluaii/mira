#ifndef MIRA_WALL_H
#define MIRA_WALL_H

#include <stddef.h>
#include <stdint.h>

/* The image fwm shows on `output`: the picker's per-monitor pick, then the
 * global one. `override` wins if set. Returns 0 and fills path, or -1. */
int wall_find(const char *output, const char *override, char *path, size_t n);
/* Decodes any image (or a video's first frame) to RGBA, scaled to cover w x h.
 * malloc'd, or NULL. */
uint8_t *wall_decode(const char *path, int w, int h);
/* Something to bend when there is no wallpaper: a soft gradient from the palette. */
uint8_t *wall_fallback(const float pal[4][3], int w, int h);

#endif
