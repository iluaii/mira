#ifndef MIRA_MUSIC_H
#define MIRA_MUSIC_H

#include <stdbool.h>

typedef struct {
    bool playing;      /* a player is playing and its cover was read */
    float pal[4][3];   /* dark, mid, accent, light from the cover */
    int gen;           /* bumps on every new cover */
} MusicState;

void music_start(void);
void music_stop(void);
MusicState music_get(void);

#endif
