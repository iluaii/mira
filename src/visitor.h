#ifndef MIRA_VISITOR_H
#define MIRA_VISITOR_H

#include "gfx.h"

/* Paper cut-outs from the labyrinth that now and then wander over any scene:
 * a butterfly crossing a nebula, a swarm of them, an eye opening in the sky,
 * flowers and hearts falling. */
typedef struct Visitor Visitor;

Visitor *visitor_create(void);
/* Starts a visit now, whatever the timer says. */
void visitor_start(Visitor *v, float aspect);
/* every: mean seconds between visits (0 = none start); allowed: false keeps
 * new ones from starting (a labyrinth scene is already all cut-outs). */
void visitor_draw(Visitor *v, Gfx *g, const FrameIn *in, float every, bool allowed, float dt);
/* For the log: what is visiting, or NULL. */
const char *visitor_what(const Visitor *v);
void visitor_destroy(Visitor *v);

#endif
