#ifndef MIRA_GEN_H
#define MIRA_GEN_H

#include <stdint.h>

typedef struct {
    uint64_t seed;
    char desc[256];   /* human-readable: family, ops, colour mode */
} SceneInfo;

/*
 * A seed is a genome of four 16-bit genes:
 *   [63:58] kind  [57:48] variant  — what the scene is and its shape
 *   [47:32] bending                — the chain of space operations
 *   [31:16] colour
 *   [15:0]  behaviour              — feedback, how windows act
 * so the same seed is always the same scene, and two seeds can be crossed.
 */
enum { GEN_CAT_ABSTRACT, GEN_CAT_WALL, GEN_CAT_SIM, GEN_CAT_SPACE, GEN_CAT_LAB, GEN_CAT_COUNT };

int gen_kind_count(void);
const char *gen_kind_name(int kind);
int gen_kind_cat(int kind);
int gen_is_sim(int kind);
/* index among the simulations (SIM_* in sim.h) */
int gen_sim_index(int kind);
int gen_seed_kind(uint64_t seed);
uint64_t gen_seed(int kind, uint64_t bits);
/* child of two seeds, usually with one gene mutated */
uint64_t gen_breed(uint64_t a, uint64_t b, uint64_t rnd);

/* Fragment shader for a shader kind (NULL for simulations). malloc'd GLSL ES 3.00. */
char *gen_scene(uint64_t seed, SceneInfo *info);

/* Fixed shaders. */
extern const char *gen_vertex_src;
extern const char *gen_composite_src;
extern const char *gen_blit_src;
/* Paper cut-outs drawn over the finished picture (visitor.c). */
extern const char *gen_visitor_src;
int gen_lab_palettes(void);
/* bg1, bg2, then four cut-out colours: 18 floats */
const float *gen_lab_palette(int i);

#endif
