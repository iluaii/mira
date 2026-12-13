#ifndef MIRA_WEATHER_H
#define MIRA_WEATHER_H

#include "config.h"
#include "gfx.h"

enum { WX_NONE, WX_SNOW, WX_RAIN, WX_STORM };

typedef struct {
    int kind;       /* WX_* */
    float amount;   /* 0..1 */
    float wind;     /* -1..1, sideways drift */
    char what[64];  /* for the log */
} Weather;

/* What the sky should do now: the config's choice, the real weather (when
 * [weather] online is on, fetched in the background), or the season. */
Weather weather_now(const Config *c);
void weather_stop(void);

typedef struct Overlay Overlay;
Overlay *overlay_create(void);
/* Draws over what gfx_finish put on the screen. */
void overlay_draw(Overlay *o, Gfx *g, const FrameIn *in, const Weather *w, bool piles, float dt);
void overlay_destroy(Overlay *o);

#endif
