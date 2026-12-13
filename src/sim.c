/*
 * Three simulations that grow instead of loop:
 *   slime    — Physarum: agents follow and lay trails, compute shaders, ES 3.1
 *   reaction — Gray-Scott reaction-diffusion, feed/kill varied by the wallpaper
 *   fluid    — stable fluids; the wallpaper is the paint, windows and the
 *              pointer stir it, beats splash it
 * Every number comes from the seed, so a seed is always the same organism.
 */
#include "sim.h"
#include "gen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- small helpers ---------- */

typedef struct { uint64_t s; } R;
static uint64_t rn(R *r) {
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static float rf(R *r) { return (float)(rn(r) >> 40) / 16777216.0f; }
static float rr(R *r, float a, float b) { return a + (b - a) * rf(r); }

static GLuint tex2d(GLenum ifmt, int w, int h, GLenum fmt, GLenum type, const void *data, GLenum filter) {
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

static GLuint fbo_for(GLuint tex) {
    GLuint f;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return f;
}

typedef struct { GLuint tex[2], fbo[2]; int cur; int w, h; } Pair;

static void pair_make(Pair *p, int w, int h, const float *init) {
    p->w = w;
    p->h = h;
    p->cur = 0;
    for (int i = 0; i < 2; i++) {
        p->tex[i] = tex2d(GL_RGBA16F, w, h, GL_RGBA, init ? GL_FLOAT : GL_HALF_FLOAT, init, GL_LINEAR);
        p->fbo[i] = fbo_for(p->tex[i]);
        if (!init) { glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); }
    }
}
static void pair_free(Pair *p) {
    glDeleteTextures(2, p->tex);
    glDeleteFramebuffers(2, p->fbo);
}
static GLuint pr(Pair *p) { return p->tex[p->cur]; }
static void pw(Pair *p) { glBindFramebuffer(GL_FRAMEBUFFER, p->fbo[p->cur ^ 1]); glViewport(0, 0, p->w, p->h); }
static void pswap(Pair *p) { p->cur ^= 1; }

static GLuint prog(const char *fs) {
    char err[4096];
    GLuint p = gfx_program(gen_vertex_src, fs, err, sizeof err);
    if (!p) fprintf(stderr, "mira: sim shader: %s\n", err);
    return p;
}

static void bindt(GLuint p, const char *name, int unit, GLuint tex) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(glGetUniformLocation(p, name), unit);
}
#define U1(p, n, v) glUniform1f(glGetUniformLocation(p, n), v)
#define U2(p, n, a, b) glUniform2f(glGetUniformLocation(p, n), a, b)
#define U3(p, n, a, b, c) glUniform3f(glGetUniformLocation(p, n), a, b, c)
#define U4(p, n, a, b, c, d) glUniform4f(glGetUniformLocation(p, n), a, b, c, d)
#define UI(p, n, v) glUniform1i(glGetUniformLocation(p, n), v)

static void draw(void) { glDrawArrays(GL_TRIANGLES, 0, 3); }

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

static void common_uniforms(GLuint p, Gfx *g, const FrameIn *in, int w, int h) {
    U2(p, "uRes", (float)w, (float)h);
    bindt(p, "uWall", 6, g->wall);
    bindt(p, "uAmb", 7, g->amb);
    U1(p, "uAmbW", g->amb_on && in->ambpic ? in->ambw : 0.0f);
}

/* window centre in GL uv */
static void win_uv(const FrameIn *in, int i, float *x, float *y) {
    *x = in->win[i][0] + in->win[i][2] * 0.5f;
    *y = 1.0f - (in->win[i][1] + in->win[i][3] * 0.5f);
}
static void mouse_uv(const FrameIn *in, float asp, float *x, float *y) {
    *x = in->mouse[0] / asp * 0.5f + 0.5f;
    *y = in->mouse[1] * 0.5f + 0.5f;
}

/* ---------- the simulation object ---------- */

struct Sim {
    int which;
    int rw, rh;
    float asp;
    R r;
    float t;
    int beats_seen;
    float prev_win[12][2];
    float prev_mouse[2];
    int have_prev;

    /* fluid */
    int fw, fh;
    Pair vel, pres, dye;
    GLuint div_t, div_f, curl_t, curl_f;
    GLuint p_adv, p_splat, p_curl, p_vort, p_div, p_jac, p_grad, p_dye, p_show_f;
    int fl_mode;            /* 0 wallpaper paint, 1 coloured ink */
    float fl_reinject, fl_vort, fl_swirl, fl_diss;
    int fl_emit;
    float fl_ph[8][4];

    /* reaction-diffusion */
    Pair rd;
    GLuint p_rd, p_rd_show;
    float rd_f, rd_k, rd_var, rd_dt;
    int rd_steps, rd_mode;
    float rd_pal[4][3];

    /* slime */
    Pair trail;
    GLuint dep[3], dep_f[3];
    GLuint agents;
    int nagents, species;
    GLuint p_agents, p_diffuse, p_slime_show;
    float sl_sa, sl_sd, sl_ra, sl_speed, sl_dep, sl_decay, sl_diff, sl_walla, sl_repel, sl_wina, sl_gain, sl_bg;
    int sl_mode;
    float sl_col[3][3];
};

static void cosine(R *r, float out[3], float t) {
    static float a[3], b[3], c[3], d[3];
    static int init;
    if (!init) { init = 1; }
    for (int i = 0; i < 3; i++) { a[i] = rr(r, .45f, .6f); b[i] = rr(r, .35f, .5f); c[i] = 1; d[i] = rf(r); }
    for (int i = 0; i < 3; i++) out[i] = a[i] + b[i] * cosf(6.2831853f * (c[i] * t + d[i]));
}

/* ======================= fluid ======================= */

static const char *FL_ADV = FS_HEAD
    "uniform sampler2D uVel,uSrc;uniform vec2 uVT;uniform float uDt,uDiss;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 v=texture(uVel,uv).xy;"
    "o=texture(uSrc,uv-uDt*v*uVT)*uDiss;}\n";
static const char *FL_SPLAT = FS_HEAD
    "uniform sampler2D uSrc;uniform vec2 uPt;uniform vec3 uVal;uniform float uRad,uAsp;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 d=uv-uPt;d.x*=uAsp;"
    "o=texture(uSrc,uv)+vec4(uVal*exp(-dot(d,d)/uRad),0.);}\n";
static const char *FL_CURL = FS_HEAD
    "uniform sampler2D uVel;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;"
    "float L=texture(uVel,uv-vec2(t.x,0.)).y,R=texture(uVel,uv+vec2(t.x,0.)).y,"
    "B=texture(uVel,uv-vec2(0.,t.y)).x,T=texture(uVel,uv+vec2(0.,t.y)).x;o=vec4(.5*(R-L-T+B),0.,0.,1.);}\n";
static const char *FL_VORT = FS_HEAD
    "uniform sampler2D uVel,uCurl;uniform float uK,uDt;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;"
    "float L=texture(uCurl,uv-vec2(t.x,0.)).x,R=texture(uCurl,uv+vec2(t.x,0.)).x,"
    "B=texture(uCurl,uv-vec2(0.,t.y)).x,T=texture(uCurl,uv+vec2(0.,t.y)).x,C=texture(uCurl,uv).x;"
    "vec2 f=.5*vec2(abs(T)-abs(B),abs(R)-abs(L));f/=length(f)+1e-4;f*=uK*C;f.y*=-1.;"
    "vec2 v=texture(uVel,uv).xy+f*uDt;o=vec4(clamp(v,-1000.,1000.),0.,1.);}\n";
static const char *FL_DIV = FS_HEAD
    "uniform sampler2D uVel;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;"
    "float L=texture(uVel,uv-vec2(t.x,0.)).x,R=texture(uVel,uv+vec2(t.x,0.)).x,"
    "B=texture(uVel,uv-vec2(0.,t.y)).y,T=texture(uVel,uv+vec2(0.,t.y)).y;o=vec4(.5*(R-L+T-B),0.,0.,1.);}\n";
static const char *FL_JAC = FS_HEAD
    "uniform sampler2D uP,uDiv;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;"
    "float L=texture(uP,uv-vec2(t.x,0.)).x,R=texture(uP,uv+vec2(t.x,0.)).x,"
    "B=texture(uP,uv-vec2(0.,t.y)).x,T=texture(uP,uv+vec2(0.,t.y)).x;"
    "o=vec4((L+R+B+T-texture(uDiv,uv).x)*.25,0.,0.,1.);}\n";
static const char *FL_GRAD = FS_HEAD
    "uniform sampler2D uP,uVel;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;"
    "float L=texture(uP,uv-vec2(t.x,0.)).x,R=texture(uP,uv+vec2(t.x,0.)).x,"
    "B=texture(uP,uv-vec2(0.,t.y)).x,T=texture(uP,uv+vec2(0.,t.y)).x;"
    "o=vec4(texture(uVel,uv).xy-vec2(R-L,T-B)*.5,0.,1.);}\n";
/* dye: advect, then relax towards the wallpaper (paint) or towards dark (ink) */
static const char *FL_DYE = FS_HEAD
    "uniform sampler2D uVel,uSrc;uniform vec2 uVT;uniform float uDt,uRe;uniform int uMode;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 v=texture(uVel,uv).xy;"
    "vec3 c=texture(uSrc,uv-uDt*v*uVT).rgb;"
    "vec3 tgt=uMode==0?wall(uv,1.):vec3(0.);"
    "o=vec4(mix(c,tgt,uRe),1.);}\n";
static const char *FL_SHOW = FS_HEAD
    "uniform sampler2D uDye,uCurl;uniform int uMode;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec3 c=texture(uDye,uv).rgb;"
    "float cu=texture(uCurl,uv).x;"
    "vec2 t=1./vec2(textureSize(uDye,0));"
    "float gx=luma(texture(uDye,uv+vec2(t.x,0.)).rgb)-luma(texture(uDye,uv-vec2(t.x,0.)).rgb);"
    "float gy=luma(texture(uDye,uv+vec2(0.,t.y)).rgb)-luma(texture(uDye,uv-vec2(0.,t.y)).rgb);"
    "vec3 n=normalize(vec3(-gx*6.,-gy*6.,1.));float sp=pow(max(dot(n,normalize(vec3(.4,.6,.7))),0.),24.);"
    "c=c*(.9+.15*n.z)+sp*.12+abs(cu)*.0015*(uMode==1?c:vec3(.4));"
    "o=vec4(c,1.);}\n";

static void fl_splat(Sim *s, Pair *p, float x, float y, float a, float b, float c, float rad) {
    pw(p);
    glUseProgram(s->p_splat);
    bindt(s->p_splat, "uSrc", 0, pr(p));
    U2(s->p_splat, "uRes", (float)p->w, (float)p->h);
    U2(s->p_splat, "uPt", x, y);
    U3(s->p_splat, "uVal", a, b, c);
    U1(s->p_splat, "uRad", rad);
    U1(s->p_splat, "uAsp", s->asp);
    draw();
    pswap(p);
}

static int fl_create(Sim *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    s->fw = (int)cfg->fluid_res;
    s->fh = (int)(s->fw / s->asp + 0.5f);
    pair_make(&s->vel, s->fw, s->fh, NULL);
    pair_make(&s->pres, s->fw, s->fh, NULL);
    pair_make(&s->dye, s->rw / 2, s->rh / 2, NULL);
    s->div_t = tex2d(GL_RGBA16F, s->fw, s->fh, GL_RGBA, GL_HALF_FLOAT, NULL, GL_LINEAR);
    s->div_f = fbo_for(s->div_t);
    s->curl_t = tex2d(GL_RGBA16F, s->fw, s->fh, GL_RGBA, GL_HALF_FLOAT, NULL, GL_LINEAR);
    s->curl_f = fbo_for(s->curl_t);
    s->p_adv = prog(FL_ADV); s->p_splat = prog(FL_SPLAT); s->p_curl = prog(FL_CURL); s->p_vort = prog(FL_VORT);
    s->p_div = prog(FL_DIV); s->p_jac = prog(FL_JAC); s->p_grad = prog(FL_GRAD); s->p_dye = prog(FL_DYE);
    s->p_show_f = prog(FL_SHOW);
    if (!s->p_adv || !s->p_splat || !s->p_curl || !s->p_vort || !s->p_div || !s->p_jac || !s->p_grad || !s->p_dye ||
        !s->p_show_f)
        return -1;
    s->fl_mode = rf(&s->r) < 0.65f ? 0 : 1;
    s->fl_reinject = s->fl_mode == 0 ? rr(&s->r, 0.012f, 0.035f) : rr(&s->r, 0.004f, 0.012f);
    s->fl_vort = rr(&s->r, 1.5f, 8);
    s->fl_swirl = rr(&s->r, 60, 180);
    s->fl_diss = rr(&s->r, 0.985f, 0.998f);
    s->fl_emit = 2 + (int)(rf(&s->r) * 4);
    for (int i = 0; i < s->fl_emit; i++)
        for (int k = 0; k < 4; k++) s->fl_ph[i][k] = rr(&s->r, 0, 6.2831853f);
    /* start with the wallpaper already on the canvas */
    if (s->fl_mode == 0) {
        for (int i = 0; i < 2; i++) {
            glBindFramebuffer(GL_FRAMEBUFFER, s->dye.fbo[i]);
            glViewport(0, 0, s->dye.w, s->dye.h);
            glUseProgram(s->p_dye);
            bindt(s->p_dye, "uVel", 0, pr(&s->vel));
            bindt(s->p_dye, "uSrc", 1, pr(&s->dye));
            U2(s->p_dye, "uRes", (float)s->dye.w, (float)s->dye.h);
            U2(s->p_dye, "uVT", 1.0f / s->fw, 1.0f / s->fh);
            U1(s->p_dye, "uDt", 0);
            U1(s->p_dye, "uRe", 1);
            UI(s->p_dye, "uMode", 0);
            bindt(s->p_dye, "uWall", 6, g->wall);
            bindt(s->p_dye, "uAmb", 7, g->amb);
            U1(s->p_dye, "uAmbW", 0);
            draw();
        }
    }
    snprintf(desc, dn, "fluid | %s | vort %.0f | %d emitters", s->fl_mode ? "ink" : "paint", s->fl_vort, s->fl_emit);
    return 0;
}

static void fl_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    float vdt = dt;
    float bass = in->audio[0] * in->react[0];
    /* forces: wandering emitters */
    for (int i = 0; i < s->fl_emit; i++) {
        float *ph = s->fl_ph[i];
        float x = 0.5f + 0.38f * sinf(s->t * (0.11f + i * 0.03f) + ph[0]);
        float y = 0.5f + 0.36f * cosf(s->t * (0.09f + i * 0.025f) + ph[1]);
        float a = s->t * (0.3f + i * 0.07f) + ph[2];
        float f = s->fl_swirl * (1 + bass * 2 + in->energy);
        fl_splat(s, &s->vel, x, y, cosf(a) * f * dt, sinf(a) * f * dt, 0, 0.012f);
        if (s->fl_mode == 1) {
            float c[3];
            R cr = {(uint64_t)(i * 977 + 13)};
            cosine(&cr, c, s->t * 0.03f + i * 0.21f);
            fl_splat(s, &s->dye, x, y, c[0] * dt * 2.2f, c[1] * dt * 2.2f, c[2] * dt * 2.2f, 0.0025f);
        }
    }
    /* windows push the fluid as they move; a fresh window puffs */
    for (int i = 0; i < in->nwin; i++) {
        float x, y;
        win_uv(in, i, &x, &y);
        if (s->have_prev) {
            float vx = (x - s->prev_win[i][0]) / fmaxf(dt, 1e-3f), vy = (y - s->prev_win[i][1]) / fmaxf(dt, 1e-3f);
            if (fabsf(vx) + fabsf(vy) > 0.01f && fabsf(vx) + fabsf(vy) < 20)
                fl_splat(s, &s->vel, x, y, vx * s->fw * 0.6f * in->react[3], vy * s->fh * 0.6f * in->react[3], 0, 0.01f);
        }
        if (in->wini[i][3] > 0.3f)
            fl_splat(s, &s->vel, x, y, (rf(&s->r) - 0.5f) * 300 * in->wini[i][3] * dt * in->react[3],
                     (rf(&s->r) - 0.5f) * 300 * in->wini[i][3] * dt * in->react[3], 0, 0.006f);
        s->prev_win[i][0] = x;
        s->prev_win[i][1] = y;
    }
    /* the pointer drags it; a click splashes colour */
    if (in->mouse[3] > 0.01f && in->react[2] > 0) {
        float x, y;
        mouse_uv(in, s->asp, &x, &y);
        if (s->have_prev) {
            float vx = (x - s->prev_mouse[0]) / fmaxf(dt, 1e-3f), vy = (y - s->prev_mouse[1]) / fmaxf(dt, 1e-3f);
            fl_splat(s, &s->vel, x, y, vx * s->fw * 0.8f * in->react[2], vy * s->fh * 0.8f * in->react[2], 0, 0.002f);
        }
        if (in->mouse[2] > 0.9f) {
            float c[3];
            cosine(&s->r, c, rf(&s->r));
            fl_splat(s, &s->dye, x, y, c[0], c[1], c[2], 0.002f);
        }
        s->prev_mouse[0] = x;
        s->prev_mouse[1] = y;
    }
    s->have_prev = 1;
    /* beats */
    if (in->beat > 0.95f && in->react[0] > 0) {
        float x = rr(&s->r, 0.15f, 0.85f), y = rr(&s->r, 0.15f, 0.85f), a = rf(&s->r) * 6.2831853f;
        fl_splat(s, &s->vel, x, y, cosf(a) * 600 * in->react[0], sinf(a) * 600 * in->react[0], 0, 0.006f);
        if (s->fl_mode == 1) {
            float c[3];
            cosine(&s->r, c, rf(&s->r));
            fl_splat(s, &s->dye, x, y, c[0] * .8f, c[1] * .8f, c[2] * .8f, 0.004f);
        }
    }

    /* curl + vorticity */
    glBindFramebuffer(GL_FRAMEBUFFER, s->curl_f);
    glViewport(0, 0, s->fw, s->fh);
    glUseProgram(s->p_curl);
    U2(s->p_curl, "uRes", (float)s->fw, (float)s->fh);
    bindt(s->p_curl, "uVel", 0, pr(&s->vel));
    draw();
    pw(&s->vel);
    glUseProgram(s->p_vort);
    U2(s->p_vort, "uRes", (float)s->fw, (float)s->fh);
    bindt(s->p_vort, "uVel", 0, pr(&s->vel));
    bindt(s->p_vort, "uCurl", 1, s->curl_t);
    U1(s->p_vort, "uK", s->fl_vort);
    U1(s->p_vort, "uDt", vdt);
    draw();
    pswap(&s->vel);
    /* divergence + pressure */
    glBindFramebuffer(GL_FRAMEBUFFER, s->div_f);
    glViewport(0, 0, s->fw, s->fh);
    glUseProgram(s->p_div);
    U2(s->p_div, "uRes", (float)s->fw, (float)s->fh);
    bindt(s->p_div, "uVel", 0, pr(&s->vel));
    draw();
    glUseProgram(s->p_jac);
    U2(s->p_jac, "uRes", (float)s->fw, (float)s->fh);
    for (int i = 0; i < 24; i++) {
        pw(&s->pres);
        bindt(s->p_jac, "uP", 0, pr(&s->pres));
        bindt(s->p_jac, "uDiv", 1, s->div_t);
        draw();
        pswap(&s->pres);
    }
    pw(&s->vel);
    glUseProgram(s->p_grad);
    U2(s->p_grad, "uRes", (float)s->fw, (float)s->fh);
    bindt(s->p_grad, "uP", 0, pr(&s->pres));
    bindt(s->p_grad, "uVel", 1, pr(&s->vel));
    draw();
    pswap(&s->vel);
    /* advect velocity, then dye */
    pw(&s->vel);
    glUseProgram(s->p_adv);
    U2(s->p_adv, "uRes", (float)s->fw, (float)s->fh);
    bindt(s->p_adv, "uVel", 0, pr(&s->vel));
    bindt(s->p_adv, "uSrc", 1, pr(&s->vel));
    U2(s->p_adv, "uVT", 1.0f / s->fw, 1.0f / s->fh);
    U1(s->p_adv, "uDt", vdt);
    U1(s->p_adv, "uDiss", s->fl_diss);
    draw();
    pswap(&s->vel);
    pw(&s->dye);
    glUseProgram(s->p_dye);
    common_uniforms(s->p_dye, g, in, s->dye.w, s->dye.h);
    bindt(s->p_dye, "uVel", 0, pr(&s->vel));
    bindt(s->p_dye, "uSrc", 1, pr(&s->dye));
    U2(s->p_dye, "uVT", 1.0f / s->fw, 1.0f / s->fh);
    U1(s->p_dye, "uDt", vdt);
    U1(s->p_dye, "uRe", s->fl_reinject);
    UI(s->p_dye, "uMode", s->fl_mode);
    draw();
    pswap(&s->dye);
    /* show */
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_show_f);
    common_uniforms(s->p_show_f, g, in, g->rw, g->rh);
    bindt(s->p_show_f, "uDye", 0, pr(&s->dye));
    bindt(s->p_show_f, "uCurl", 1, s->curl_t);
    UI(s->p_show_f, "uMode", s->fl_mode);
    draw();
}

/* ======================= reaction-diffusion ======================= */

static const char *RD_STEP = FS_HEAD
    "uniform sampler2D uS;uniform vec2 uFK;uniform float uVar,uDt;\n"
    "uniform vec4 uWin[12];uniform vec4 uWinI[12];uniform int uNWin;uniform vec4 uMouse;uniform vec4 uDrop;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;\n"
    " vec2 c=texture(uS,uv).xy;\n"
    " vec2 l=-c+.2*(texture(uS,uv+vec2(t.x,0.)).xy+texture(uS,uv-vec2(t.x,0.)).xy+texture(uS,uv+vec2(0.,t.y)).xy+texture(uS,uv-vec2(0.,t.y)).xy)\n"
    "   +.05*(texture(uS,uv+t).xy+texture(uS,uv-t).xy+texture(uS,uv+vec2(t.x,-t.y)).xy+texture(uS,uv-vec2(t.x,-t.y)).xy);\n"
    " float w=luma(wall(uv,2.))-.5;\n"
    " float F=uFK.x+w*uVar*.012,K=uFK.y+w*uVar*.004;\n"
    " float a=c.x,b=c.y,r=a*b*b;\n"
    " a+=(l.x-r+F*(1.-a))*uDt;b+=(.5*l.y+r-(K+F)*b)*uDt;\n"
    " float asp=uRes.x/uRes.y;\n"
    " for(int i=0;i<12;i++){if(i>=uNWin)break;vec2 wc=vec2(uWin[i].x+uWin[i].z*.5,1.-(uWin[i].y+uWin[i].w*.5));"
    "vec2 d=(uv-wc)*vec2(asp,1.);if(length(d)<.012*(1.+uWinI[i].w*2.)&&uWinI[i].w>.2)b=1.;}\n"
    " if(uMouse.w>.01){vec2 d=(uv-uMouse.xy)*vec2(asp,1.);if(length(d)<.006+uMouse.z*.02)b=max(b,.9);}\n"
    " if(uDrop.z>0.){vec2 d=(uv-uDrop.xy)*vec2(asp,1.);if(length(d)<uDrop.z)b=1.;}\n"
    " o=vec4(clamp(a,0.,1.),clamp(b,0.,1.),0.,1.);}\n";
static const char *RD_SHOW = FS_HEAD
    "uniform sampler2D uS;uniform int uMode;uniform vec3 uC0,uC1,uC2;uniform float uT;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 t=1./vec2(textureSize(uS,0));\n"
    " float v=texture(uS,uv).y;\n"
    " float gx=texture(uS,uv+vec2(t.x,0.)).y-texture(uS,uv-vec2(t.x,0.)).y;\n"
    " float gy=texture(uS,uv+vec2(0.,t.y)).y-texture(uS,uv-vec2(0.,t.y)).y;\n"
    " vec3 n=normalize(vec3(-gx*14.,-gy*14.,1.));vec3 L=normalize(vec3(-.4,.6,.7));\n"
    " float dif=max(dot(n,L),0.);float sp=pow(max(dot(reflect(-L,n),vec3(0.,0.,1.)),0.),30.);\n"
    " float m=smoothstep(.12,.32,v);\n"
    " vec3 w=wall(uv,.5);vec3 c;\n"
    " if(uMode==0)c=mix(w*.18,w*1.25,m);\n"
    " else if(uMode==1)c=mix(uC0*.15,mix(uC1,uC2,smoothstep(.25,.45,v)),m);\n"
    " else c=mix(w*1.05,uC1*1.2,m*.85);\n"
    " c=c*(.55+.6*dif)+sp*.35*m;\n"
    " o=vec4(c,1.);}\n";

static int rd_create(Sim *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    static const struct { float f, k; const char *name; } presets[] = {
        {0.0545f, 0.062f, "coral"}, {0.0367f, 0.0649f, "mitosis"}, {0.078f, 0.061f, "worms"},
        {0.029f, 0.057f, "maze"},   {0.035f, 0.065f, "spots"},     {0.026f, 0.051f, "chaos"},
        {0.037f, 0.06f, "fingerprint"}, {0.039f, 0.058f, "labyrinth"},
    };
    int pi = (int)(rf(&s->r) * 8) % 8;
    s->rd_f = presets[pi].f + rr(&s->r, -0.002f, 0.002f);
    s->rd_k = presets[pi].k + rr(&s->r, -0.001f, 0.001f);
    s->rd_var = rr(&s->r, 0, 1.0f);
    s->rd_dt = 1.0f;
    s->rd_steps = (int)cfg->rd_steps;
    s->rd_mode = (int)(rf(&s->r) * 3) % 3;
    for (int i = 0; i < 3; i++) cosine(&s->r, s->rd_pal[i], 0.2f + i * 0.33f);
    int w = s->rw / 2, h = s->rh / 2;
    float *init = malloc((size_t)w * h * 4 * sizeof(float));
    for (int i = 0; i < w * h; i++) { init[i * 4] = 1; init[i * 4 + 1] = 0; init[i * 4 + 2] = 0; init[i * 4 + 3] = 1; }
    int seeds = 20 + (int)(rf(&s->r) * 60);
    for (int k = 0; k < seeds; k++) {
        int cx = (int)(rf(&s->r) * w), cy = (int)(rf(&s->r) * h), rad = 3 + (int)(rf(&s->r) * 8);
        for (int y = cy - rad; y <= cy + rad; y++)
            for (int x = cx - rad; x <= cx + rad; x++)
                if (x >= 0 && y >= 0 && x < w && y < h && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= rad * rad)
                    init[(y * w + x) * 4 + 1] = 1;
    }
    pair_make(&s->rd, w, h, init);
    free(init);
    s->p_rd = prog(RD_STEP);
    s->p_rd_show = prog(RD_SHOW);
    if (!s->p_rd || !s->p_rd_show) return -1;
    static const char *modes[] = {"wallpaper", "palette", "inlay"};
    snprintf(desc, dn, "reaction | %s | %s | var %.2f", presets[pi].name, modes[s->rd_mode], s->rd_var);
    return 0;
}

static void rd_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    float drop[4] = {0, 0, 0, 0};
    if (in->beat > 0.95f && in->react[0] > 0) {
        drop[0] = rr(&s->r, 0.1f, 0.9f);
        drop[1] = rr(&s->r, 0.1f, 0.9f);
        drop[2] = 0.01f + 0.015f * in->react[0];
    }
    float mx, my;
    mouse_uv(in, s->asp, &mx, &my);
    glUseProgram(s->p_rd);
    common_uniforms(s->p_rd, g, in, s->rd.w, s->rd.h);
    U2(s->p_rd, "uFK", s->rd_f, s->rd_k);
    U1(s->p_rd, "uVar", s->rd_var);
    glUniform4fv(glGetUniformLocation(s->p_rd, "uWin"), 12, &in->win[0][0]);
    glUniform4fv(glGetUniformLocation(s->p_rd, "uWinI"), 12, &in->wini[0][0]);
    UI(s->p_rd, "uNWin", in->react[3] > 0 ? in->nwin : 0);
    U4(s->p_rd, "uMouse", mx, my, in->mouse[2], in->mouse[3] * in->react[2]);
    /* sound and energy make it grow faster */
    int steps = (int)(s->rd_steps * (1 + in->audio[3] * in->react[0] * 0.5f + in->energy * 0.3f));
    for (int i = 0; i < steps; i++) {
        pw(&s->rd);
        bindt(s->p_rd, "uS", 0, pr(&s->rd));
        U1(s->p_rd, "uDt", s->rd_dt);
        U4(s->p_rd, "uDrop", drop[0], drop[1], i == 0 ? drop[2] : 0, 0);
        draw();
        pswap(&s->rd);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_rd_show);
    common_uniforms(s->p_rd_show, g, in, g->rw, g->rh);
    bindt(s->p_rd_show, "uS", 0, pr(&s->rd));
    UI(s->p_rd_show, "uMode", s->rd_mode);
    U3(s->p_rd_show, "uC0", s->rd_pal[0][0], s->rd_pal[0][1], s->rd_pal[0][2]);
    U3(s->p_rd_show, "uC1", s->rd_pal[1][0], s->rd_pal[1][1], s->rd_pal[1][2]);
    U3(s->p_rd_show, "uC2", s->rd_pal[2][0], s->rd_pal[2][1], s->rd_pal[2][2]);
    U1(s->p_rd_show, "uT", s->t);
    draw();
}

/* ======================= slime mould ======================= */

static const char *SL_AGENTS =
    "#version 310 es\n"
    "#extension GL_OES_shader_image_atomic : require\n"
    "precision highp float;precision highp int;precision highp uimage2D;\n"
    "layout(local_size_x=256)in;\n"
    "layout(std430,binding=0)buffer Ag{vec4 ag[];};\n"
    "layout(r32ui,binding=0)uniform highp uimage2D uD0;\n"
    "layout(r32ui,binding=1)uniform highp uimage2D uD1;\n"
    "layout(r32ui,binding=2)uniform highp uimage2D uD2;\n"
    "uniform highp sampler2D uTrail,uWall;\n"
    "uniform vec2 uSize;uniform int uN;uniform float uSA,uSD,uRA,uSpeed,uDep,uWallA,uRepel,uWinA,uT;\n"
    "uniform vec4 uWin[12];uniform vec4 uWinI[12];uniform int uNWin;uniform vec4 uMouse;\n"
    "float hash(uint x){x^=x>>16;x*=0x7feb352dU;x^=x>>15;x*=0x846ca68bU;x^=x>>16;return float(x)/4294967295.;}\n"
    "float sense(vec2 pos,int sp){vec2 uv=pos/uSize;vec4 t=textureLod(uTrail,uv,0.);\n"
    " float own=sp==0?t.r:(sp==1?t.g:t.b);float all=t.r+t.g+t.b;\n"
    " float w=dot(textureLod(uWall,vec2(uv.x,1.-uv.y),1.5).rgb,vec3(.299,.587,.114));\n"
    " float v=own-(all-own)*uRepel+w*uWallA;float asp=uSize.x/uSize.y;\n"
    " for(int i=0;i<12;i++){if(i>=uNWin)break;vec2 c=vec2(uWin[i].x+uWin[i].z*.5,1.-(uWin[i].y+uWin[i].w*.5));"
    "vec2 d=(uv-c)*vec2(asp,1.);v+=exp(-dot(d,d)*25.)*uWinI[i].x*(1.+uWinI[i].y+uWinI[i].w*2.)*uWinA;}\n"
    " if(uMouse.w>.01){vec2 d=(uv-uMouse.xy)*vec2(asp,1.);v+=exp(-dot(d,d)*80.)*uMouse.w*(3.+uMouse.z*8.);}\n"
    " return v;}\n"
    "void main(){uint i=gl_GlobalInvocationID.x;if(int(i)>=uN)return;\n"
    " vec4 a=ag[i];vec2 p=a.xy;float an=a.z;int sp=int(a.w);\n"
    " float F=sense(p+vec2(cos(an),sin(an))*uSD,sp);\n"
    " float L=sense(p+vec2(cos(an+uSA),sin(an+uSA))*uSD,sp);\n"
    " float R=sense(p+vec2(cos(an-uSA),sin(an-uSA))*uSD,sp);\n"
    " float rnd=hash(i*1664525u+uint(uT*977.)*1013904223u);\n"
    " if(F>L&&F>R){}else if(F<L&&F<R)an+=(rnd-.5)*2.*uRA;else if(L>R)an+=uRA*rnd;else an-=uRA*rnd;\n"
    " p+=vec2(cos(an),sin(an))*uSpeed;p=mod(p+uSize,uSize);\n"
    " ag[i]=vec4(p,an,a.w);\n"
    " ivec2 ip=ivec2(p);uint d=uint(uDep);\n"
    " if(sp==0)imageAtomicAdd(uD0,ip,d);else if(sp==1)imageAtomicAdd(uD1,ip,d);else imageAtomicAdd(uD2,ip,d);}\n";
static const char *SL_DIFFUSE =
    "#version 300 es\n"
    "precision highp float;precision highp int;precision highp usampler2D;\n"
    "out vec4 o;uniform sampler2D uTrail;uniform usampler2D uD0,uD1,uD2;uniform vec2 uRes;uniform float uDecay,uDiff,uScale;\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;ivec2 ip=ivec2(gl_FragCoord.xy);\n"
    " vec4 c=texture(uTrail,uv);vec4 b=vec4(0.);\n"
    " for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++)b+=texture(uTrail,uv+vec2(x,y)*t);b/=9.;\n"
    " vec3 d=vec3(float(texelFetch(uD0,ip,0).r),float(texelFetch(uD1,ip,0).r),float(texelFetch(uD2,ip,0).r))*uScale;\n"
    " o=vec4(min(mix(c.rgb,b.rgb,uDiff)*uDecay+d,vec3(60.)),1.);}\n";
static const char *SL_SHOW = FS_HEAD
    "uniform sampler2D uTrail;uniform vec3 uC0,uC1,uC2;uniform float uGain,uBg;uniform int uMode;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec3 t=texture(uTrail,uv).rgb*uGain;vec3 m=1.-exp(-t);\n"
    " vec3 w=wall(uv,.5);vec3 c;\n"
    " if(uMode==0)c=uC0*m.r+uC1*m.g+uC2*m.b+w*uBg;\n"
    " else c=w*min(m.r+m.g+m.b,1.4)*1.5+w*uBg+pow(m.r+m.g+m.b,3.)*.15;\n"
    " o=vec4(c,1.);}\n";

static int sl_create(Sim *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    if (!g->es31) return -1;
    int w = s->rw / 2, h = s->rh / 2;
    pair_make(&s->trail, w, h, NULL);
    for (int i = 0; i < 3; i++) {
        glGenTextures(1, &s->dep[i]);
        glBindTexture(GL_TEXTURE_2D, s->dep[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        s->dep_f[i] = fbo_for(s->dep[i]);
        GLuint zero[4] = {0, 0, 0, 0};
        glClearBufferuiv(GL_COLOR, 0, zero);
    }
    s->species = 1 + (int)(rf(&s->r) * 3);
    if (s->species > 3) s->species = 3;
    s->nagents = (int)cfg->physarum_agents;
    if (s->nagents > w * h / 2) s->nagents = w * h / 2;   /* small previews */
    if (s->nagents < 1024) s->nagents = 1024;
    float *ag = malloc((size_t)s->nagents * 4 * sizeof(float));
    int layout = (int)(rf(&s->r) * 3);
    for (int i = 0; i < s->nagents; i++) {
        float x, y, a;
        if (layout == 0) { x = rf(&s->r) * w; y = rf(&s->r) * h; a = rf(&s->r) * 6.2831853f; }
        else {
            float rad = (layout == 1 ? sqrtf(rf(&s->r)) * 0.35f : 0.3f + rf(&s->r) * 0.03f) * h;
            float th = rf(&s->r) * 6.2831853f;
            x = w * 0.5f + cosf(th) * rad;
            y = h * 0.5f + sinf(th) * rad;
            a = th + (layout == 1 ? 3.14159f : 1.5708f);
        }
        ag[i * 4] = x; ag[i * 4 + 1] = y; ag[i * 4 + 2] = a;
        ag[i * 4 + 3] = (float)(i % s->species);
    }
    glGenBuffers(1, &s->agents);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, s->agents);
    glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)s->nagents * 16, ag, GL_DYNAMIC_COPY);
    free(ag);
    char err[4096];
    s->p_agents = gfx_program(NULL, SL_AGENTS, err, sizeof err);
    if (!s->p_agents) { fprintf(stderr, "mira: slime compute: %s\n", err); return -1; }
    s->p_diffuse = prog(SL_DIFFUSE);
    s->p_slime_show = prog(SL_SHOW);
    if (!s->p_diffuse || !s->p_slime_show) return -1;
    float scale = h / 384.0f;   /* parameters are tuned at 384 rows; keep the look at any size */
    s->sl_sa = rr(&s->r, 0.25f, 1.0f);
    s->sl_sd = rr(&s->r, 6, 28) * scale;
    s->sl_ra = rr(&s->r, 0.2f, 0.8f);
    s->sl_speed = rr(&s->r, 0.8f, 1.8f) * scale;
    s->sl_dep = rr(&s->r, 40, 120);
    s->sl_decay = rr(&s->r, 0.88f, 0.96f);
    s->sl_diff = rr(&s->r, 0.2f, 0.7f);
    s->sl_walla = rf(&s->r) < 0.6f ? rr(&s->r, 0.5f, 3.0f) : 0;
    s->sl_repel = s->species > 1 ? rr(&s->r, 0.3f, 1.2f) : 0;
    s->sl_wina = rr(&s->r, 1, 4);
    s->sl_gain = rr(&s->r, 0.15f, 0.4f);
    s->sl_mode = rf(&s->r) < 0.4f ? 1 : 0;
    s->sl_bg = rr(&s->r, 0, s->sl_mode ? 0.12f : 0.18f);
    for (int i = 0; i < 3; i++) cosine(&s->r, s->sl_col[i], 0.15f + i * 0.31f);
    snprintf(desc, dn, "slime | %d agents, %d species | %s | wall %.1f | sense %.0f@%.0f°",
             s->nagents, s->species, s->sl_mode ? "paints the wallpaper" : "colour", s->sl_walla, s->sl_sd,
             s->sl_sa * 57.3f);
    return 0;
}

static void sl_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    int w = s->trail.w, h = s->trail.h;
    float mx, my;
    mouse_uv(in, s->asp, &mx, &my);
    float bass = in->audio[0] * in->react[0];
    glUseProgram(s->p_agents);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, s->agents);
    for (int i = 0; i < 3; i++) glBindImageTexture(i, s->dep[i], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    bindt(s->p_agents, "uTrail", 0, pr(&s->trail));
    bindt(s->p_agents, "uWall", 1, g->wall);
    U2(s->p_agents, "uSize", (float)w, (float)h);
    UI(s->p_agents, "uN", s->nagents);
    U1(s->p_agents, "uSA", s->sl_sa);
    U1(s->p_agents, "uSD", s->sl_sd);
    U1(s->p_agents, "uRA", s->sl_ra);
    U1(s->p_agents, "uSpeed", s->sl_speed * (1 + bass * 0.8f + in->energy * 0.4f) * fminf(dt * 30, 3));
    U1(s->p_agents, "uDep", s->sl_dep);
    U1(s->p_agents, "uWallA", s->sl_walla);
    U1(s->p_agents, "uRepel", s->sl_repel);
    U1(s->p_agents, "uWinA", s->sl_wina * in->react[3]);
    U1(s->p_agents, "uT", s->t);
    glUniform4fv(glGetUniformLocation(s->p_agents, "uWin"), 12, &in->win[0][0]);
    glUniform4fv(glGetUniformLocation(s->p_agents, "uWinI"), 12, &in->wini[0][0]);
    UI(s->p_agents, "uNWin", in->nwin);
    U4(s->p_agents, "uMouse", mx, my, in->mouse[2], in->mouse[3] * in->react[2]);
    glDispatchCompute((GLuint)((s->nagents + 255) / 256), 1, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);

    glBindVertexArray(g->vao);
    pw(&s->trail);
    glUseProgram(s->p_diffuse);
    bindt(s->p_diffuse, "uTrail", 0, pr(&s->trail));
    for (int i = 0; i < 3; i++) {
        glActiveTexture(GL_TEXTURE1 + i);
        glBindTexture(GL_TEXTURE_2D, s->dep[i]);
    }
    UI(s->p_diffuse, "uD0", 1);
    UI(s->p_diffuse, "uD1", 2);
    UI(s->p_diffuse, "uD2", 3);
    U2(s->p_diffuse, "uRes", (float)w, (float)h);
    U1(s->p_diffuse, "uDecay", s->sl_decay);
    U1(s->p_diffuse, "uDiff", s->sl_diff);
    U1(s->p_diffuse, "uScale", 1.0f / 256.0f);
    draw();
    pswap(&s->trail);
    GLuint zero[4] = {0, 0, 0, 0};
    for (int i = 0; i < 3; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, s->dep_f[i]);
        glClearBufferuiv(GL_COLOR, 0, zero);
    }
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);

    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_slime_show);
    common_uniforms(s->p_slime_show, g, in, g->rw, g->rh);
    bindt(s->p_slime_show, "uTrail", 0, pr(&s->trail));
    U3(s->p_slime_show, "uC0", s->sl_col[0][0], s->sl_col[0][1], s->sl_col[0][2]);
    U3(s->p_slime_show, "uC1", s->sl_col[1][0], s->sl_col[1][1], s->sl_col[1][2]);
    U3(s->p_slime_show, "uC2", s->sl_col[2][0], s->sl_col[2][1], s->sl_col[2][2]);
    U1(s->p_slime_show, "uGain", s->sl_gain * (1 + in->audio[3] * in->react[0] * 0.5f));
    U1(s->p_slime_show, "uBg", s->sl_bg);
    UI(s->p_slime_show, "uMode", s->sl_mode);
    draw();
}

/* ======================= common ======================= */

Sim *sim_create(Gfx *g, int which, uint64_t seed, const Config *cfg, char *desc, size_t dn) {
    Sim *s = calloc(1, sizeof *s);
    s->which = which;
    s->rw = g->rw;
    s->rh = g->rh;
    s->asp = (float)g->rw / g->rh;
    s->r.s = seed ^ 0x5EED5EED5EEDULL;
    for (int i = 0; i < 3; i++) rn(&s->r);
    glBindVertexArray(g->vao);
    int rc = which == SIM_SLIME ? sl_create(s, g, cfg, desc, dn)
           : which == SIM_REACTION ? rd_create(s, g, cfg, desc, dn)
                                   : fl_create(s, g, cfg, desc, dn);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (rc != 0) { sim_destroy(s); return NULL; }
    return s;
}

void sim_frame(Sim *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    s->t += dt;
    glBindVertexArray(g->vao);
    if (s->which == SIM_SLIME) sl_frame(s, g, slot, in, dt);
    else if (s->which == SIM_REACTION) rd_frame(s, g, slot, in, dt);
    else fl_frame(s, g, slot, in, dt);
    glActiveTexture(GL_TEXTURE0);
}

void sim_destroy(Sim *s) {
    if (!s) return;
    if (s->vel.tex[0]) { pair_free(&s->vel); pair_free(&s->pres); pair_free(&s->dye); }
    if (s->div_t) { glDeleteTextures(1, &s->div_t); glDeleteFramebuffers(1, &s->div_f); }
    if (s->curl_t) { glDeleteTextures(1, &s->curl_t); glDeleteFramebuffers(1, &s->curl_f); }
    if (s->rd.tex[0]) pair_free(&s->rd);
    if (s->trail.tex[0]) pair_free(&s->trail);
    for (int i = 0; i < 3; i++) if (s->dep[i]) { glDeleteTextures(1, &s->dep[i]); glDeleteFramebuffers(1, &s->dep_f[i]); }
    if (s->agents) glDeleteBuffers(1, &s->agents);
    GLuint progs[] = {s->p_adv, s->p_splat, s->p_curl, s->p_vort, s->p_div, s->p_jac, s->p_grad, s->p_dye,
                      s->p_show_f, s->p_rd, s->p_rd_show, s->p_agents, s->p_diffuse, s->p_slime_show};
    for (size_t i = 0; i < sizeof progs / sizeof progs[0]; i++) if (progs[i]) glDeleteProgram(progs[i]);
    free(s);
}
