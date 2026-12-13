#ifndef MIRA_GEN_H
#define MIRA_GEN_H

#include <stdint.h>

typedef struct {
    uint64_t seed;
    char desc[256];   /* human-readable: family, ops, colour mode */
} SceneInfo;

/* Builds the fragment shader for a scene. Returns malloc'd GLSL ES 3.00. */
/* The top bit of the seed says whether the scene is built on the wallpaper,
 * so a seed means the same picture whatever the config says. */
#define GEN_WALL_BIT (1ULL << 63)
char *gen_scene(uint64_t seed, SceneInfo *info);
/* A fresh seed from 64 random bits: wall bit set with probability wallw. */
uint64_t gen_make_seed(uint64_t bits, float wallw);

/* Fixed shaders. */
extern const char *gen_vertex_src;
extern const char *gen_composite_src;
extern const char *gen_blit_src;

#endif
