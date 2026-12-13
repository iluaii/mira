#ifndef MIRA_AUDIO_H
#define MIRA_AUDIO_H

#include <stdbool.h>

typedef struct {
    float bass, mid, treble, level;  /* 0..~1, auto-gained */
    float beat;                      /* spikes to 1 on a bass onset, decays */
    int beats;                       /* counter: main sees new beats by comparing */
} AudioState;

/* Starts listening to `source` (a PulseAudio/PipeWire source; the monitor of the
 * default sink hears what you hear). Silently does nothing if that fails. */
void audio_start(const char *source, float gain);
void audio_set_gain(float gain);
void audio_stop(void);
/* A copy of the latest analysis, smoothed. */
AudioState audio_get(void);

#endif
