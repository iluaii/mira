#ifndef MIRA_CONFIG_H
#define MIRA_CONFIG_H

#include <stdint.h>

typedef struct {
    char output[64];   /* monitor mira lives on; empty = the smallest one */
    char mirror[64];   /* monitor whose windows drive the picture; empty = any other */
    float fps;         /* frame cap */
    float scale;       /* render resolution relative to the monitor */
    float opacity;     /* 1 = opaque, below 1 the wallpaper shows through */
    float idle;        /* seconds without events before scenes start rotating */
    float scene;       /* seconds one scene lasts while idle */
    float transition;  /* seconds a crossfade takes */
    float speed;       /* global time multiplier */
    float theme;       /* 0..1, how hard colours are pulled to the fwm palette */
    float favorites;   /* 0..1, chance an idle rotation picks a saved favourite */
    float wallpaper;   /* 0..1, share of scenes built on the wallpaper */
    char wallpaper_path[512]; /* empty = whatever fwm shows on `output` */
    uint64_t seed;     /* start seed, 0 = random */
} Config;

void config_defaults(Config *c);
/* Reads ~/.config/mira/config.toml if it exists. Flat TOML: key = value. */
void config_load(Config *c);

#endif
