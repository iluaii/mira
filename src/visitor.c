/*
 * Visitors: now and then a paper cut-out from the labyrinth wanders over
 * whatever is on screen. It moves on whole frames like the labyrinth itself,
 * and is drawn over the finished picture, so it never changes what a seed
 * means and costs nothing while nobody is visiting.
 */
#include "visitor.h"
#include "gen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { V_DRIFT, V_SWARM, V_EYE, V_FALL, V_COUNT };
static const char *vnames[V_COUNT] = {"a paper cut-out drifting by", "a swarm of paper butterflies",
                                      "an eye opening in the sky", "paper petals falling"};
#define MAXO 8

typedef struct {
    float x0, y0, vx, vy;     /* start and velocity, p space per second */
    float amp, freq, ph;      /* wobble */
    float size, a0, spin;
    float k, h;
} Obj;

struct Visitor {
    GLuint prog;
    GLint uRes, uT, uA, uBright, uCC, uObj, uKnd, uN;
    bool failed;
    bool active;
    int type, n;
    float t, dur, fps, aspect;
    float pal[4][3];
    Obj o[MAXO];
    uint64_t rng;
};

static float vr(Visitor *v) {
    v->rng ^= v->rng << 13;
    v->rng ^= v->rng >> 7;
    v->rng ^= v->rng << 17;
    return (float)(v->rng >> 40) / 16777216.0f;
}
static float vrr(Visitor *v, float a, float b) { return a + (b - a) * vr(v); }

Visitor *visitor_create(void) {
    Visitor *v = calloc(1, sizeof *v);
    v->rng = ((uint64_t)time(NULL) * 0x9E3779B97F4A7C15ULL) | 1;
    return v;
}

static int compile(Visitor *v) {
    if (v->prog) return 0;
    if (v->failed) return -1;
    char err[2048];
    v->prog = gfx_program(gen_vertex_src, gen_visitor_src, err, sizeof err);
    if (!v->prog) {
        fprintf(stderr, "mira: visitor shader: %s\n", err);
        v->failed = true;
        return -1;
    }
    v->uRes = glGetUniformLocation(v->prog, "uRes");
    v->uT = glGetUniformLocation(v->prog, "uT");
    v->uA = glGetUniformLocation(v->prog, "uA");
    v->uBright = glGetUniformLocation(v->prog, "uBright");
    v->uCC = glGetUniformLocation(v->prog, "CC");
    v->uObj = glGetUniformLocation(v->prog, "uObj");
    v->uKnd = glGetUniformLocation(v->prog, "uKnd");
    v->uN = glGetUniformLocation(v->prog, "uN");
    return 0;
}

void visitor_start(Visitor *v, float aspect) {
    static const int drifters[] = {0, 1, 2, 3, 4, 6, 7, 8, 9, 11};
    static const int petals[] = {0, 1, 2, 3};
    memset(v->o, 0, sizeof v->o);
    v->active = true;
    v->t = 0;
    v->aspect = aspect;
    v->type = (int)(vr(v) * V_COUNT) % V_COUNT;
    v->fps = vrr(v, 7, 11);
    const float *pl = gen_lab_palette((int)(vr(v) * gen_lab_palettes()));
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) v->pal[i][j] = pl[6 + i * 3 + j];
    float side = vr(v) < 0.5f ? -1 : 1;   /* which edge it comes in from */
    float edge = aspect + 0.6f;
    switch (v->type) {
    case V_DRIFT: {
        v->n = 1;
        v->dur = vrr(v, 16, 26);
        Obj *o = &v->o[0];
        o->size = vrr(v, 0.22f, 0.4f);
        o->x0 = -side * edge;
        o->y0 = vrr(v, -0.5f, 0.5f);
        o->vx = side * 2 * edge / v->dur;
        o->vy = vrr(v, -0.6f, 0.6f) / v->dur;
        o->amp = vrr(v, 0.05f, 0.2f);
        o->freq = vrr(v, 0.4f, 1.2f);
        o->ph = vrr(v, 0, 6.28f);
        o->a0 = vrr(v, -0.5f, 0.5f);
        o->spin = vrr(v, -0.25f, 0.25f);
        o->k = drifters[(int)(vr(v) * 10) % 10];
        o->h = vr(v);
        break;
    }
    case V_SWARM: {
        v->n = 3 + (int)(vr(v) * 4);
        v->dur = vrr(v, 14, 22);
        float y = vrr(v, -0.4f, 0.4f), sz = vrr(v, 0.09f, 0.16f);
        for (int i = 0; i < v->n; i++) {
            Obj *o = &v->o[i];
            o->size = sz * vrr(v, 0.8f, 1.25f);
            o->x0 = -side * (edge + vrr(v, 0, 0.9f));
            o->y0 = y + vrr(v, -0.25f, 0.25f);
            o->vx = side * 2 * (edge + 0.9f) / v->dur * vrr(v, 0.9f, 1.1f);
            o->vy = vrr(v, -0.3f, 0.3f) / v->dur;
            o->amp = vrr(v, 0.04f, 0.12f);
            o->freq = vrr(v, 1.2f, 2.6f);
            o->ph = vrr(v, 0, 6.28f);
            o->a0 = -side * 0.3f;
            o->spin = 0;
            o->k = 4;
            o->h = vr(v);
        }
        break;
    }
    case V_EYE: {
        v->n = 1;
        v->dur = vrr(v, 8, 14);
        Obj *o = &v->o[0];
        o->size = vrr(v, 0.35f, 0.6f);
        o->x0 = vrr(v, -aspect * 0.6f, aspect * 0.6f);
        o->y0 = vrr(v, -0.4f, 0.4f);
        o->a0 = vrr(v, -0.25f, 0.25f);
        o->amp = 0.01f;
        o->freq = 0.7f;
        o->k = 5;
        o->h = vr(v);
        break;
    }
    default: {
        v->n = 4 + (int)(vr(v) * 4);
        v->dur = vrr(v, 16, 24);
        int k = petals[(int)(vr(v) * 4) % 4];
        for (int i = 0; i < v->n; i++) {
            Obj *o = &v->o[i];
            o->size = vrr(v, 0.08f, 0.16f);
            o->x0 = vrr(v, -aspect, aspect);
            o->y0 = 1.25f + vrr(v, 0, 1.2f);
            o->vy = -(2.5f + o->y0 - 1.25f) / v->dur * vrr(v, 0.9f, 1.1f);
            o->vx = vrr(v, -0.04f, 0.04f);
            o->amp = vrr(v, 0.08f, 0.2f);
            o->freq = vrr(v, 0.5f, 1.1f);
            o->ph = vrr(v, 0, 6.28f);
            o->a0 = vrr(v, 0, 6.28f);
            o->spin = vrr(v, -0.8f, 0.8f);
            o->k = k;
            o->h = vr(v);
        }
        break;
    }
    }
}

const char *visitor_what(const Visitor *v) { return v && v->active ? vnames[v->type] : NULL; }

void visitor_destroy(Visitor *v) {
    if (!v) return;
    if (v->prog) glDeleteProgram(v->prog);
    free(v);
}

void visitor_draw(Visitor *v, Gfx *g, const FrameIn *in, float every, bool allowed, float dt) {
    float aspect = (float)g->w / (float)g->h;
    if (!v->active) {
        /* a visit is a rare event: on average one every `every` seconds */
        if (every <= 0 || !allowed || vr(v) >= dt / every) return;
        visitor_start(v, aspect);
        fprintf(stderr, "mira: visiting: %s\n", vnames[v->type]);
    }
    v->t += dt;
    if (v->t >= v->dur) { v->active = false; return; }
    if (compile(v) != 0) { v->active = false; return; }

    /* positions move on whole frames, like the labyrinth */
    float tq = floorf(v->t * v->fps) / v->fps;
    float obj[MAXO][4], knd[MAXO][4];
    memset(obj, 0, sizeof obj);
    memset(knd, 0, sizeof knd);
    for (int i = 0; i < v->n; i++) {
        Obj *o = &v->o[i];
        float s = o->size;
        if (v->type == V_EYE) {
            /* it opens on a few frames, stays, and closes again */
            float grow = fminf(fminf(tq / 1.2f, (v->dur - tq) / 1.2f), 1);
            s *= floorf(fmaxf(grow, 0) * 5) / 5;
        }
        obj[i][0] = o->x0 + o->vx * tq + (v->type == V_FALL ? o->amp * sinf(o->freq * tq + o->ph) : 0);
        obj[i][1] = o->y0 + o->vy * tq + (v->type == V_FALL ? 0 : o->amp * sinf(o->freq * tq + o->ph));
        obj[i][2] = s;
        obj[i][3] = o->a0 + o->spin * tq + 0.2f * sinf(o->freq * 0.7f * tq + o->ph);
        knd[i][0] = o->k;
        knd[i][1] = o->h;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, g->surf == EGL_NO_SURFACE ? g->fbo_screen : 0);
    glViewport(0, 0, g->w, g->h);
    glBindVertexArray(g->vao);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(v->prog);
    glUniform2f(v->uRes, (float)g->w, (float)g->h);
    glUniform1f(v->uT, fmodf(v->t, 1000.0f));
    glUniform1f(v->uA, in->opacity);
    glUniform1f(v->uBright, in->bright);
    glUniform3fv(v->uCC, 4, &v->pal[0][0]);
    glUniform4fv(v->uObj, MAXO, &obj[0][0]);
    glUniform4fv(v->uKnd, MAXO, &knd[0][0]);
    glUniform1i(v->uN, v->n);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}
