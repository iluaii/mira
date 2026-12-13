#ifndef MIRA_SIM_H
#define MIRA_SIM_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "gfx.h"

typedef struct Sim Sim;

enum { SIM_SLIME, SIM_REACTION, SIM_FLUID, SIM_LENIA, SIM_LIFE, SIM_FLOCK, SIM_SAND, SIM_COLLIDE, SIM_COUNT };
/* which simulations need compute shaders (GLES 3.1) */
#define SIM_NEEDS_COMPUTE(w) ((w) == SIM_SLIME || (w) == SIM_LIFE || (w) == SIM_FLOCK || (w) == SIM_COLLIDE)

/* A live simulation filling a scene slot. NULL if the GPU cannot run it. */
Sim *sim_create(Gfx *g, int which, uint64_t seed, const Config *cfg, char *desc, size_t dn);
/* Steps and draws into the slot's target. */
void sim_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt);
void sim_destroy(Sim *s);

/* sim2.c: lenia, life, flock, sand */
typedef struct Sim2 Sim2;
Sim2 *sim2_create(Gfx *g, int which, uint64_t seed, const Config *cfg, char *desc, size_t dn);
void sim2_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt);
void sim2_destroy(Sim2 *s);

#endif
