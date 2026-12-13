/* Helpers shared by the simulations (sim.c, sim2.c). */
#ifndef MIRA_SIMUTIL_H
#define MIRA_SIMUTIL_H
#include "sim.h"
#include "gen.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- small helpers ---------- */

typedef struct { uint64_t s; } R;
static inline uint64_t rn(R *r) {
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static inline float rf(R *r) { return (float)(rn(r) >> 40) / 16777216.0f; }
static inline float rr(R *r, float a, float b) { return a + (b - a) * rf(r); }

static inline GLuint tex2d(GLenum ifmt, int w, int h, GLenum fmt, GLenum type, const void *data, GLenum filter) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

static inline GLuint fbo_for(GLuint tex) {
    GLuint f;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return f;
}

typedef struct { GLuint tex[2], fbo[2]; int cur; int w, h; } Pair;

static inline void pair_make(Pair *p, int w, int h, const float *init) {
    p->w = w;
    p->h = h;
    p->cur = 0;
    for (int i = 0; i < 2; i++) {
        p->tex[i] = tex2d(GL_RGBA16F, w, h, GL_RGBA, init ? GL_FLOAT : GL_HALF_FLOAT, init, GL_LINEAR);
        p->fbo[i] = fbo_for(p->tex[i]);
        if (!init) { glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); }
    }
}
static inline void pair_free(Pair *p) {
    glDeleteTextures(2, p->tex);
    glDeleteFramebuffers(2, p->fbo);
}
static inline GLuint pr(Pair *p) { return p->tex[p->cur]; }
static inline void pw(Pair *p) { glBindFramebuffer(GL_FRAMEBUFFER, p->fbo[p->cur ^ 1]); glViewport(0, 0, p->w, p->h); }
static inline void pswap(Pair *p) { p->cur ^= 1; }

static inline GLuint prog(const char *fs) {
    char err[4096];
    GLuint p = gfx_program(gen_vertex_src, fs, err, sizeof err);
    if (!p) fprintf(stderr, "mira: sim shader: %s\n", err);
    return p;
}

static inline void bindt(GLuint p, const char *name, int unit, GLuint tex) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(glGetUniformLocation(p, name), unit);
}
#define U1(p, n, v) glUniform1f(glGetUniformLocation(p, n), v)
#define U2(p, n, a, b) glUniform2f(glGetUniformLocation(p, n), a, b)
#define U3(p, n, a, b, c) glUniform3f(glGetUniformLocation(p, n), a, b, c)
#define U4(p, n, a, b, c, d) glUniform4f(glGetUniformLocation(p, n), a, b, c, d)
#define UI(p, n, v) glUniform1i(glGetUniformLocation(p, n), v)

static inline void draw(void) { glDrawArrays(GL_TRIANGLES, 0, 3); }

/* shared by the fragment shaders: wallpaper/ambient lookup in GL uv (y up) */
#define FS_HEAD \
    "#version 300 es\n" \
    "precision highp float;\nprecision highp int;\n" \
    "out vec4 o;\n" \
    "uniform vec2 uRes;\n" \
    "uniform sampler2D uWall,uAmb;\n" \
    "uniform float uAmbW;\n" \
    "float luma(vec3 c){return dot(c,vec3(.299,.587,.114));}\n" \
    "vec3 wall(vec2 uv,float l){vec2 u=vec2(uv.x,1.-uv.y);vec3 a=textureLod(uWall,u,l).rgb;" \
    "if(uAmbW>.001)a=mix(a,textureLod(uAmb,u,max(l-2.,0.)).rgb,uAmbW);return a;}\n" \
    "float h21(vec2 p){vec3 p3=fract(vec3(p.xyx)*.1031);p3+=dot(p3,p3.yzx+33.33);return fract((p3.x+p3.y)*p3.z);}\n" \
    "float vnoise(vec2 p){vec2 i=floor(p),f=fract(p);vec2 u=f*f*(3.-2.*f);" \
    "return mix(mix(h21(i),h21(i+vec2(1,0)),u.x),mix(h21(i+vec2(0,1)),h21(i+vec2(1,1)),u.x),u.y);}\n"

static inline void common_uniforms(GLuint p, Gfx *g, const FrameIn *in, int w, int h) {
    U2(p, "uRes", (float)w, (float)h);
    bindt(p, "uWall", 6, g->wall);
    bindt(p, "uAmb", 7, g->amb);
    U1(p, "uAmbW", g->amb_on && in->ambpic ? in->ambw : 0.0f);
}

/* window centre in GL uv */
static inline void win_uv(const FrameIn *in, int i, float *x, float *y) {
    *x = in->win[i][0] + in->win[i][2] * 0.5f;
    *y = 1.0f - (in->win[i][1] + in->win[i][3] * 0.5f);
}
static inline void mouse_uv(const FrameIn *in, float asp, float *x, float *y) {
    *x = in->mouse[0] / asp * 0.5f + 0.5f;
    *y = in->mouse[1] * 0.5f + 0.5f;
}


#endif
