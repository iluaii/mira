#ifndef MIRA_SIM_H
#define MIRA_SIM_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "gfx.h"

typedef struct Sim Sim;

enum { SIM_SLIME, SIM_REACTION, SIM_FLUID };

/* A live simulation filling a scene slot. NULL if the GPU cannot run it. */
Sim *sim_create(Gfx *g, int which, uint64_t seed, const Config *cfg, char *desc, size_t dn);
/* Steps and draws into the slot's target. */
void sim_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt);
void sim_destroy(Sim *s);

#endif
