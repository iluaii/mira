/*
 * Four more simulations:
 *   lenia  — continuous Game of Life: soft creatures that glide, split and die
 *   life   — particle life: coloured particles attract and repel each other by
 *            a random rule table, and organisms assemble themselves
 *   flock  — boids: murmurations that steer round windows and scatter on beats
 *   sand   — falling sand: the wallpaper crumbles, piles up on the windows of
 *            the other monitor, and drains away
 * lenia and sand are fragment-shader cellular automata; life and flock are
 * compute shaders (GLES 3.1) drawn as point sprites.
 */
#include "simutil.h"

/* ---------- palette ---------- */

static void pal_make(R *r, float out[8][3], int n) {
    float a[3], b[3], d[3], f = rr(r, 0.6f, 1.0f);
    for (int i = 0; i < 3; i++) { a[i] = rr(r, .45f, .6f); b[i] = rr(r, .35f, .5f); d[i] = rf(r); }
    float off = rf(r);
    for (int k = 0; k < n; k++) {
        float t = off + k * f / n;
        for (int i = 0; i < 3; i++) out[k][i] = fmaxf(0, a[i] + b[i] * cosf(6.2831853f * (t + d[i])));
    }
}

static void upal(GLuint p, const char *name, float c[8][3], int n) {
    glUniform3fv(glGetUniformLocation(p, name), n, &c[0][0]);
}

struct Sim2 {
    int which;
    R r;
    float t, asp;
    int frame;
    float pal[8][3];
    int mode;

    /* lenia */
    Pair st;
    GLuint p_step, p_show, p_mass, p_fill;
    GLuint mass_tex, mass_fbo;
    float lr, mu, sig, ldt, beta[3];
    int nb;
    double next_mass;
    float drop[4];

    /* particles (life, flock) */
    GLuint buf[2], vao[2];
    int cur, n, k;
    float M[64];
    GLuint p_comp, p_draw, p_fade;
    Pair trail;
    float rmax, force, fric, size, decay;
    float wa, wc, ws, vmin, vmax, rn_, rs;
    float scare[4];

    /* sand */
    int gw, gh;
    int sand_mode;          /* 0 crumble, 1 pour */
    double phase_t;
    int phase;              /* 0 falling, 1 draining */
    float emit[4][3];       /* x, speed, phase */
    int nemit;
    float hole;

    /* collision */
    double cx[2][3], cv[2][3], cm[2];
    float view[9];
    double sim_t, end_t;
    float fade, eps2, zoom, tscale;
    GLuint p_cdraw;
};

/* ======================= lenia ======================= */

static const char *LE_STEP = FS_HEAD
    "uniform sampler2D uS;uniform float uR,uMu,uSig,uDt;uniform vec3 uBeta;uniform int uNB;\n"
    "uniform vec4 uDrop;\n"
    "float bell(float x,float m,float s){return exp(-(x-m)*(x-m)/(2.*s*s));}\n"
    "void main(){vec2 t=1./uRes;vec2 uv=gl_FragCoord.xy*t;\n"
    " float sum=0.,ws=0.;int R=int(uR);\n"
    " for(int y=-R;y<=R;y++)for(int x=-R;x<=R;x++){\n"
    "  float r=length(vec2(x,y))/uR;if(r>1.)continue;\n"
    "  float br=r*float(uNB);int bi=min(int(br),2);float b=bi==0?uBeta.x:(bi==1?uBeta.y:uBeta.z);\n"
    "  float k=b*bell(fract(br),.5,.15);sum+=texture(uS,uv+vec2(x,y)*t).r*k;ws+=k;}\n"
    " float u=sum/ws;float g=bell(u,uMu,uSig)*2.-1.;\n"
    " vec4 c=texture(uS,uv);float a=clamp(c.r+uDt*g,0.,1.);\n"
    " if(uDrop.z>0.){vec2 d=(uv-uDrop.xy)*vec2(uRes.x/uRes.y,1.);float l=length(d);"
    "if(l<uDrop.z)a=max(a,step(.35,h21(gl_FragCoord.xy+uDrop.w))*smoothstep(uDrop.z,uDrop.z*.5,l));}\n"
    " o=vec4(a,mix(c.g,a,.06),g*.5+.5,1.);}\n";

static const char *LE_SHOW = FS_HEAD
    "uniform sampler2D uS;uniform vec3 uPal[8];uniform int uMode;uniform float uT;\n"
    "vec3 pal(float x){x=clamp(x,0.,1.)*6.;int i=int(x);return mix(uPal[i],uPal[min(i+1,7)],fract(x));}\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 t=1./vec2(textureSize(uS,0));\n"
    " vec4 s=texture(uS,uv);float a=s.r;\n"
    " float gx=texture(uS,uv+vec2(t.x,0.)).r-texture(uS,uv-vec2(t.x,0.)).r;\n"
    " float gy=texture(uS,uv+vec2(0.,t.y)).r-texture(uS,uv-vec2(0.,t.y)).r;\n"
    " vec2 gr=vec2(gx,gy);float m=smoothstep(.08,.45,a);float rim=smoothstep(.0,.25,length(gr))*(1.-m*.6);\n"
    " vec3 c;\n"
    " if(uMode==0){vec3 bg=wall(uv,3.)*.13;c=bg+pal(a*.8+s.b*.2)*m*1.1+pal(.9)*rim*.6+pal(.3)*s.g*.35;}\n"
    " else if(uMode==1){vec3 w=wall(uv-gr*.06,1.);c=mix(w*.35,w*1.15+.06,m)+rim*.35+s.g*.08;}\n"
    " else{vec3 w=mix(vec3(luma(wall(uv,2.))),wall(uv,2.),.35)*.9+.12;c=mix(w,pal(a)*.25,m)-rim*.15;}\n"
    " o=vec4(c,1.);}\n";

/* mass on a coarse grid, into one RGBA8 pixel: r = mass*4 */
static const char *LE_MASS = FS_HEAD
    "uniform sampler2D uS;\n"
    "void main(){float m=0.;for(int y=0;y<18;y++)for(int x=0;x<32;x++)m+=texture(uS,(vec2(x,y)+.5)/vec2(32.,18.)).r;"
    "o=vec4(clamp(m/576.*4.,0.,1.),0.,0.,1.);}\n";

static void le_seed(Sim2 *s, float *data, int w, int h, int blobs) {
    for (int b = 0; b < blobs; b++) {
        int cx = (int)(rf(&s->r) * w), cy = (int)(rf(&s->r) * h);
        int rad = (int)(s->lr * rr(&s->r, 1.0f, 2.2f));
        for (int y = -rad; y <= rad; y++)
            for (int x = -rad; x <= rad; x++) {
                if (x * x + y * y > rad * rad) continue;
                int px = ((cx + x) % w + w) % w, py = ((cy + y) % h + h) % h;
                if (rf(&s->r) < 0.6f) data[(py * w + px) * 4] = rf(&s->r);
            }
    }
}

static int le_create(Sim2 *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    static const struct { float r, mu, sig, b0, b1, b2; int nb; const char *name; } pre[] = {
        {13, 0.150f, 0.0150f, 1, 0, 0, 1, "orbium"},
        {12, 0.150f, 0.0170f, 1, 0, 0, 1, "gliders"},
        {10, 0.140f, 0.0160f, 1, 0, 0, 1, "swimmers"},
        {12, 0.220f, 0.0290f, 1, .5f, 0, 2, "rings"},
        {13, 0.260f, 0.0360f, .5f, 1, .667f, 3, "geminium"},
        {11, 0.170f, 0.0200f, 1, 0, 0, 1, "colonies"},
    };
    int pi = (int)(rf(&s->r) * 6) % 6;
    s->lr = pre[pi].r;
    s->mu = pre[pi].mu * rr(&s->r, 0.98f, 1.02f);
    s->sig = pre[pi].sig * rr(&s->r, 0.97f, 1.04f);
    s->beta[0] = pre[pi].b0; s->beta[1] = pre[pi].b1; s->beta[2] = pre[pi].b2;
    s->nb = pre[pi].nb;
    s->ldt = 0.1f;
    s->mode = (int)(rf(&s->r) * 3) % 3;
    pal_make(&s->r, s->pal, 8);
    int h = (int)rr(&s->r, 170, 240), w = (int)(h * s->asp);
    if (s->asp < 1) { w = h; h = (int)(w / s->asp); }   /* portrait: the short side sets the size */
    float *data = calloc((size_t)w * h * 4, sizeof(float));
    le_seed(s, data, w, h, 8 + (int)(rf(&s->r) * 10));
    pair_make(&s->st, w, h, data);
    free(data);
    s->p_step = prog(LE_STEP);
    s->p_show = prog(LE_SHOW);
    s->p_mass = prog(LE_MASS);
    if (!s->p_step || !s->p_show || !s->p_mass) return -1;
    s->mass_tex = tex2d(GL_RGBA8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL, GL_NEAREST);
    s->mass_fbo = fbo_for(s->mass_tex);
    static const char *modes[] = {"glow", "glass", "ink"};
    snprintf(desc, dn, "lenia | %s | %s | %dx%d", pre[pi].name, modes[s->mode], w, h);
    return 0;
}

static void le_reseed(Sim2 *s, int blobs) {
    int w = s->st.w, h = s->st.h;
    float *data = calloc((size_t)w * h * 4, sizeof(float));
    le_seed(s, data, w, h, blobs);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, s->st.tex[i]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT, data);
    }
    free(data);
}

static void le_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    /* drops: a window opening, a beat, a click */
    float drop[4] = {0, 0, 0, 0};
    for (int i = 0; i < in->nwin; i++)
        if (in->wini[i][3] > 0.6f && in->react[3] > 0 && rf(&s->r) < 0.1f) {
            win_uv(in, i, &drop[0], &drop[1]);
            drop[2] = 0.05f;
        }
    if (in->beat > 0.95f && in->react[0] > 0 && rf(&s->r) < 0.35f) {
        drop[0] = rf(&s->r); drop[1] = rf(&s->r); drop[2] = 0.04f + 0.03f * in->react[0];
    }
    if (in->mouse[2] > 0.9f && in->react[2] > 0) { mouse_uv(in, s->asp, &drop[0], &drop[1]); drop[2] = 0.05f; }
    drop[3] = rf(&s->r) * 100;
    /* frames come at 30 fps; lenia's clock runs ~10 steps a second at dt .1, bass hurries it */
    int steps = 1 + (in->audio[0] * in->react[0] > 0.6f ? 1 : 0);
    glUseProgram(s->p_step);
    for (int i = 0; i < steps; i++) {
        pw(&s->st);
        common_uniforms(s->p_step, g, in, s->st.w, s->st.h);
        bindt(s->p_step, "uS", 0, pr(&s->st));
        U1(s->p_step, "uR", s->lr);
        U1(s->p_step, "uMu", s->mu);
        U1(s->p_step, "uSig", s->sig);
        U1(s->p_step, "uDt", s->ldt * fminf(dt * 30, 2) * 0.5f);
        U3(s->p_step, "uBeta", s->beta[0], s->beta[1], s->beta[2]);
        UI(s->p_step, "uNB", s->nb);
        U4(s->p_step, "uDrop", drop[0], drop[1], i == 0 ? drop[2] : 0, drop[3]);
        draw();
        pswap(&s->st);
    }
    /* keep it alive: reseed when everything died or it boiled over */
    if (s->t > s->next_mass) {
        s->next_mass = s->t + 1.5;
        glBindFramebuffer(GL_FRAMEBUFFER, s->mass_fbo);
        glViewport(0, 0, 1, 1);
        glUseProgram(s->p_mass);
        bindt(s->p_mass, "uS", 0, pr(&s->st));
        U2(s->p_mass, "uRes", 1, 1);
        draw();
        uint8_t px[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        float mass = px[0] / 255.0f / 4.0f;
        if (mass < 0.002f) le_reseed(s, 8 + (int)(rf(&s->r) * 10));
        else if (mass > 0.22f) {
            /* boiling: nudge the growth centre up a little and start over */
            s->mu *= 1.03f;
            le_reseed(s, 6);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_show);
    common_uniforms(s->p_show, g, in, g->rw, g->rh);
    bindt(s->p_show, "uS", 0, pr(&s->st));
    upal(s->p_show, "uPal", s->pal, 8);
    UI(s->p_show, "uMode", s->mode);
    U1(s->p_show, "uT", s->t);
    draw();
}

/* ======================= particles: life and flock ======================= */

#define PART_HEAD \
    "#version 310 es\n" \
    "precision highp float;precision highp int;\n" \
    "layout(local_size_x=256)in;\n" \
    "struct P{vec4 a;vec4 b;};\n" \
    "layout(std430,binding=0)readonly buffer In{P pin[];};\n" \
    "layout(std430,binding=1)writeonly buffer Out{P pout[];};\n" \
    "shared vec4 tile[256];shared vec4 tilev[256];\n" \
    "uniform int uN;uniform float uAsp,uDt,uT;\n" \
    "uniform vec4 uWin[12];uniform vec4 uWinI[12];uniform int uNWin;uniform float uWinA;\n" \
    "uniform vec4 uMouse;uniform vec4 uScare;\n" \
    "vec2 wrapd(vec2 d){d.x-=uAsp*round(d.x/uAsp);d.y-=round(d.y);return d;}\n" \
    /* push out of windows (world: x 0..asp, y 0..1 up) */ \
    "vec2 winforce(vec2 p){vec2 f=vec2(0.);for(int i=0;i<12;i++){if(i>=uNWin)break;" \
    "vec2 c=vec2((uWin[i].x+uWin[i].z*.5)*uAsp,1.-(uWin[i].y+uWin[i].w*.5));vec2 hs=vec2(uWin[i].z*uAsp,uWin[i].w)*.5+.02;" \
    "vec2 d=p-c;float r=length(d)+1e-4;float R=min(hs.x,hs.y)*.6;float k=smoothstep(R,0.,r)*uWinI[i].x*(1.+uWinI[i].y+uWinI[i].w*4.);" \
    "f+=(d/r*.8+vec2(-d.y,d.x)/r*.6)*k;}" \
    "return f*uWinA;}\n"

static const char *LIFE_COMP = PART_HEAD
    "uniform int uK;uniform float uM[64];uniform float uRmax,uForce,uFric;\n"
    "float pf(float r,float a){const float b=.3;return r<b?r/b-1.:a*(1.-abs(2.*r-1.-b)/(1.-b));}\n"
    "void main(){uint i=gl_GlobalInvocationID.x;uint l=gl_LocalInvocationID.x;bool live=int(i)<uN;\n"
    " P me=live?pin[i]:P(vec4(0.),vec4(0.));int ty=int(me.b.x);vec2 f=vec2(0.);\n"
    " for(int base=0;base<uN;base+=256){int j=base+int(l);\n"
    "  tile[l]=j<uN?vec4(pin[j].a.xy,pin[j].b.x,1.):vec4(0.);barrier();\n"
    "  for(int k=0;k<256;k++){vec4 o=tile[k];if(o.w==0.)continue;vec2 d=wrapd(o.xy-me.a.xy);float r=length(d);\n"
    "   if(r>0.&&r<uRmax)f+=d/r*pf(r/uRmax,uM[ty*uK+int(o.z)]);}\n"
    "  barrier();}\n"
    " if(!live)return;\n"
    " vec2 p=me.a.xy,v=me.a.zw;\n"
    " v=v*uFric+(f*uRmax*uForce+winforce(p))*uDt;\n"
    " if(uMouse.w>.01){vec2 d=wrapd(uMouse.xy-p);float r=length(d);v+=d/(r+.02)*exp(-r*r*60.)*uMouse.w*(.6-uMouse.z*3.)*uDt;}\n"
    " if(uScare.z>0.){vec2 d=wrapd(p-uScare.xy);float r=length(d);v+=d/(r+.01)*exp(-r*r/(uScare.z*uScare.z))*uScare.w;}\n"
    " p+=v*uDt;p.x=mod(p.x,uAsp);p.y=mod(p.y,1.);\n"
    " pout[i]=P(vec4(p,v),me.b);}\n";

static const char *FLOCK_COMP = PART_HEAD
    "uniform float uRn,uRs,uWa,uWc,uWs,uVmin,uVmax;\n"
    "void main(){uint i=gl_GlobalInvocationID.x;uint l=gl_LocalInvocationID.x;bool live=int(i)<uN;\n"
    " P me=live?pin[i]:P(vec4(0.),vec4(0.));float ty=me.b.x;\n"
    " vec2 coh=vec2(0.),ali=vec2(0.),sep=vec2(0.);float cnt=0.;\n"
    " for(int base=0;base<uN;base+=256){int j=base+int(l);\n"
    "  if(j<uN){tile[l]=vec4(pin[j].a.xy,pin[j].b.x,1.);tilev[l]=vec4(pin[j].a.zw,0.,0.);}else tile[l]=vec4(0.);barrier();\n"
    "  for(int k=0;k<256;k++){vec4 o=tile[k];if(o.w==0.)continue;vec2 d=wrapd(o.xy-me.a.xy);float r=length(d);\n"
    "   if(r>0.&&r<uRn){if(r<uRs)sep-=d/r*(1.-r/uRs);if(o.z==ty){coh+=d;ali+=tilev[k].xy;cnt+=1.;}}}\n"
    "  barrier();}\n"
    " if(!live)return;\n"
    " vec2 p=me.a.xy,v=me.a.zw;\n"
    " if(cnt>0.){v+=(ali/cnt-v)*uWa*uDt+coh/cnt*uWc*uDt;}\n"
    " v+=sep*uWs*uDt+winforce(p)*uDt*2.;\n"
    /* a slow wind per species keeps the flocks travelling */
    " float a=uT*.05+ty*2.1;v+=vec2(cos(a),sin(a))*.02*uDt;\n"
    " if(uMouse.w>.01){vec2 d=wrapd(p-uMouse.xy);float r=length(d);v+=d/(r+.01)*exp(-r*r*40.)*uMouse.w*2.*uDt;}\n"
    " if(uScare.z>0.){vec2 d=wrapd(p-uScare.xy);float r=length(d);v+=d/(r+.01)*exp(-r*r/(uScare.z*uScare.z))*uScare.w*1.5;}\n"
    " float sp=length(v);if(sp>uVmax)v*=uVmax/sp;else if(sp<uVmin)v*=uVmin/max(sp,1e-4);\n"
    " p+=v*uDt;p.x=mod(p.x,uAsp);p.y=mod(p.y,1.);\n"
    " pout[i]=P(vec4(p,v),me.b);}\n";

static const char *PART_VS =
    "#version 300 es\n"
    "precision highp float;precision highp int;\n"
    "layout(location=0)in vec4 a;layout(location=1)in vec4 b;\n"
    "uniform float uAsp,uSize,uVmax;uniform vec3 uPal[8];uniform int uFlock;\n"
    "out vec3 vc;out vec2 vd;\n"
    "void main(){vec2 p=a.xy/vec2(uAsp,1.)*2.-1.;gl_Position=vec4(p,0.,1.);\n"
    " float sp=length(a.zw);vd=sp>0.?a.zw/sp:vec2(1.,0.);vd.x/=uAsp;vd=normalize(vd);\n"
    " gl_PointSize=uSize;vc=uPal[int(b.x)]*(uFlock==1?.7+.6*sp/uVmax:1.);}\n";

static const char *PART_FS =
    "#version 300 es\n"
    "precision highp float;precision highp int;in vec3 vc;in vec2 vd;out vec4 o;uniform int uFlock;uniform float uGain;\n"
    "void main(){vec2 q=gl_PointCoord-.5;q.y=-q.y;float a;\n"
    " if(uFlock==1){vec2 r=vec2(dot(q,vd),dot(q,vec2(-vd.y,vd.x)));"
    "float w=.13*(1.-smoothstep(-.4,.45,r.x));a=smoothstep(.02,0.,abs(r.y)-w)*smoothstep(.45,.3,abs(r.x));}\n"
    " else{float d=length(q)*2.;a=exp(-d*d*5.)+exp(-d*d*40.);}\n"
    " o=vec4(vc*a*uGain,a);}\n";

static const char *PART_FADE = FS_HEAD
    "uniform sampler2D uS;uniform float uDecay;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;o=vec4(texture(uS,uv).rgb*uDecay,1.);}\n";

static const char *PART_SHOW = FS_HEAD
    "uniform sampler2D uS;uniform int uMode;uniform vec3 uSky;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec3 t=texture(uS,uv).rgb;vec3 m=1.-exp(-t*1.6);\n"
    " vec3 w=wall(uv,1.5);vec3 c;\n"
    " if(uMode==0)c=w*.12+m;\n"
    " else if(uMode==1)c=mix(w*.55+uSky*.15,vec3(0.),clamp(luma(m)*1.4,0.,.92))+m*.35;\n"
    " else c=w*(.25+luma(m)*1.4)+m*.25;\n"
    " o=vec4(c,1.);}\n";

static int part_create(Sim2 *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    if (!g->es31) return -1;
    bool flock = s->which == SIM_FLOCK;
    char err[4096];
    s->p_comp = gfx_program(NULL, flock ? FLOCK_COMP : LIFE_COMP, err, sizeof err);
    if (!s->p_comp) { fprintf(stderr, "mira: %s compute: %s\n", flock ? "flock" : "life", err); return -1; }
    s->p_draw = gfx_program(PART_VS, PART_FS, err, sizeof err);
    if (!s->p_draw) { fprintf(stderr, "mira: particle draw: %s\n", err); return -1; }
    s->p_fade = prog(PART_FADE);
    s->p_show = prog(PART_SHOW);
    if (!s->p_fade || !s->p_show) return -1;

    s->k = flock ? 1 + (int)(rf(&s->r) * 3) : 3 + (int)(rf(&s->r) * 4);
    s->n = flock ? 1024 * (2 + (int)(rf(&s->r) * 2)) : 1024 * (2 + (int)(rf(&s->r) * 3));
    pal_make(&s->r, s->pal, 8);
    for (int i = 0; i < s->k * s->k; i++) s->M[i] = rr(&s->r, -1, 1);
    s->rmax = rr(&s->r, 0.07f, 0.13f);
    s->force = rr(&s->r, 6, 12);
    s->fric = rr(&s->r, 0.72f, 0.86f);
    s->rn_ = rr(&s->r, 0.03f, 0.07f);
    s->rs = s->rn_ * rr(&s->r, 0.25f, 0.4f);
    s->wa = rr(&s->r, 1.5f, 4);
    s->wc = rr(&s->r, 0.4f, 1.2f);
    s->ws = rr(&s->r, 2.0f, 5.0f);
    s->vmin = rr(&s->r, 0.05f, 0.1f);
    s->vmax = s->vmin * rr(&s->r, 2, 3.5f);
    s->size = flock ? rr(&s->r, 10, 16) * g->rh / 1536.0f * 2 : rr(&s->r, 5, 9) * g->rh / 1536.0f * 2;
    s->decay = flock ? rr(&s->r, 0.75f, 0.9f) : rr(&s->r, 0.55f, 0.85f);
    s->mode = (int)(rf(&s->r) * 3) % 3;

    float *d = malloc((size_t)s->n * 8 * sizeof(float));
    int layout = (int)(rf(&s->r) * 2);
    for (int i = 0; i < s->n; i++) {
        float x = rf(&s->r) * s->asp, y = rf(&s->r);
        if (layout == 1 && !flock) {
            float a = rf(&s->r) * 6.2831853f, rad = sqrtf(rf(&s->r)) * 0.3f;
            x = s->asp * 0.5f + cosf(a) * rad;
            y = 0.5f + sinf(a) * rad;
        }
        float a = rf(&s->r) * 6.2831853f, v = flock ? s->vmin : 0;
        d[i * 8 + 0] = x; d[i * 8 + 1] = y; d[i * 8 + 2] = cosf(a) * v; d[i * 8 + 3] = sinf(a) * v;
        d[i * 8 + 4] = (float)(i % s->k); d[i * 8 + 5] = d[i * 8 + 6] = d[i * 8 + 7] = 0;
    }
    glGenBuffers(2, s->buf);
    glGenVertexArrays(2, s->vao);
    for (int i = 0; i < 2; i++) {
        glBindBuffer(GL_ARRAY_BUFFER, s->buf[i]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s->n * 32, d, GL_DYNAMIC_COPY);
        glBindVertexArray(s->vao[i]);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (void *)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
    }
    glBindVertexArray(g->vao);
    free(d);
    pair_make(&s->trail, g->rw / 2, g->rh / 2, NULL);
    static const char *modes[] = {"glow", "silhouette", "lit wallpaper"};
    if (flock)
        snprintf(desc, dn, "flock | %d birds, %d flocks | %s | speed %.2f-%.2f", s->n, s->k, modes[s->mode], s->vmin, s->vmax);
    else
        snprintf(desc, dn, "life | %d particles, %d kinds | %s | reach %.2f", s->n, s->k, modes[s->mode], s->rmax);
    return 0;
}

static void part_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    bool flock = s->which == SIM_FLOCK;
    float mx, my;
    mouse_uv(in, s->asp, &mx, &my);
    mx *= s->asp;
    if (in->beat > 0.95f && in->react[0] > 0) {
        s->scare[0] = rf(&s->r) * s->asp; s->scare[1] = rf(&s->r);
        s->scare[2] = flock ? 0.15f : 0.08f;
        s->scare[3] = (flock ? 0.4f : 0.25f) * in->react[0];
    } else {
        s->scare[3] *= 0.8f;
        if (s->scare[3] < 0.01f) s->scare[2] = 0;
    }
    float bass = in->audio[0] * in->react[0];
    GLuint p = s->p_comp;
    glUseProgram(p);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, s->buf[s->cur]);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, s->buf[s->cur ^ 1]);
    UI(p, "uN", s->n);
    U1(p, "uAsp", s->asp);
    U1(p, "uDt", fminf(dt, 1.0f / 20) * (1 + bass * 0.5f + in->energy * 0.3f));
    U1(p, "uT", s->t);
    glUniform4fv(glGetUniformLocation(p, "uWin"), 12, &in->win[0][0]);
    glUniform4fv(glGetUniformLocation(p, "uWinI"), 12, &in->wini[0][0]);
    UI(p, "uNWin", in->nwin);
    U1(p, "uWinA", in->react[3]);
    U4(p, "uMouse", mx, my, in->mouse[2], in->mouse[3] * in->react[2]);
    U4(p, "uScare", s->scare[0], s->scare[1], s->scare[2], s->scare[3]);
    if (flock) {
        U1(p, "uRn", s->rn_); U1(p, "uRs", s->rs);
        U1(p, "uWa", s->wa); U1(p, "uWc", s->wc); U1(p, "uWs", s->ws);
        U1(p, "uVmin", s->vmin); U1(p, "uVmax", s->vmax * (1 + bass * 0.4f));
    } else {
        UI(p, "uK", s->k);
        glUniform1fv(glGetUniformLocation(p, "uM"), 64, s->M);
        U1(p, "uRmax", s->rmax);
        U1(p, "uForce", s->force);
        U1(p, "uFric", powf(s->fric, fminf(dt * 30, 3)));
    }
    glDispatchCompute((GLuint)((s->n + 255) / 256), 1, 1);
    glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    s->cur ^= 1;

    /* trails: fade, then add the particles */
    glBindVertexArray(g->vao);
    pw(&s->trail);
    glUseProgram(s->p_fade);
    U2(s->p_fade, "uRes", (float)s->trail.w, (float)s->trail.h);
    bindt(s->p_fade, "uS", 0, pr(&s->trail));
    U1(s->p_fade, "uDecay", s->decay);
    draw();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(s->p_draw);
    U1(s->p_draw, "uAsp", s->asp);
    U1(s->p_draw, "uSize", s->size * (1 + in->audio[2] * in->react[1] * 0.3f));
    U1(s->p_draw, "uVmax", s->vmax);
    UI(s->p_draw, "uFlock", flock ? 1 : 0);
    U1(s->p_draw, "uGain", flock ? 0.55f : 0.35f);
    upal(s->p_draw, "uPal", s->pal, 8);
    glBindVertexArray(s->vao[s->cur]);
    glDrawArrays(GL_POINTS, 0, s->n);
    glDisable(GL_BLEND);
    pswap(&s->trail);
    glBindVertexArray(g->vao);

    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_show);
    common_uniforms(s->p_show, g, in, g->rw, g->rh);
    bindt(s->p_show, "uS", 0, pr(&s->trail));
    UI(s->p_show, "uMode", s->mode);
    U3(s->p_show, "uSky", s->pal[7][0], s->pal[7][1], s->pal[7][2]);
    draw();
}

/* ======================= sand ======================= */

/* cells: rgb colour, a > .5 sand. Margolus blocks, gravity down (-y). */
static const char *SAND_STEP = FS_HEAD
    "uniform sampler2D uS;uniform int uFrame;uniform float uDrain,uT;\n"
    "uniform vec4 uWin[12];uniform int uNWin;\n"
    "uniform vec4 uEmit[4];uniform int uNEmit;uniform float uRate,uRow;uniform int uMode;uniform vec3 uPal[8];\n"
    "uniform vec4 uMouse;\n"
    "ivec2 S;\n"
    "bool solid(ivec2 c){vec2 u=(vec2(c)+.5)/vec2(S);u.y=1.-u.y;"
    "for(int i=0;i<12;i++){if(i>=uNWin)break;vec4 w=uWin[i];float y0=w.y+.02;"
    "if(abs(u.x-(w.x+w.z*.5))<w.z*.22&&u.y>y0&&u.y<y0+.012)return true;}return false;}\n"
    /* -1 wall, 0 empty, 1 sand */
    "int kind(ivec2 c,out vec4 v){v=vec4(0.);if(c.x<0||c.x>=S.x)return -1;if(c.y>=S.y)return -1;"
    "if(c.y<0)return uDrain>.5?0:-1;if(solid(c))return -1;v=texelFetch(uS,c,0);return v.a>.5?1:0;}\n"
    "float hb(ivec2 b){return h21(vec2(b)+vec2(float(uFrame)*.618,float(uFrame)*1.37));}\n"
    "void main(){S=textureSize(uS,0);ivec2 p=ivec2(gl_FragCoord.xy);\n"
    " ivec2 off=(uFrame&1)==1?ivec2(1,1):ivec2(0,0);\n"
    " ivec2 b=(p-off+2)/2-1;ivec2 bl=b*2+off;\n"
    " float r=hb(b);bool flip=r<.5;\n"
    " ivec2 cTL=bl+ivec2(flip?1:0,1),cTR=bl+ivec2(flip?0:1,1),cBL=bl+ivec2(flip?1:0,0),cBR=bl+ivec2(flip?0:1,0);\n"
    " vec4 vTL,vTR,vBL,vBR;int TL=kind(cTL,vTL),TR=kind(cTR,vTR),BL=kind(cBL,vBL),BR=kind(cBR,vBR);\n"
    " vec4 E=vec4(0.);\n"
    /* straight falls */
    " if(TL==1&&BL==0){vBL=vTL;vTL=E;TL=0;BL=1;}\n"
    " if(TR==1&&BR==0){vBR=vTR;vTR=E;TR=0;BR=1;}\n"
    /* slides */
    " float r2=fract(r*7.13);\n"
    " if(TL==1&&BL!=0&&BR==0&&TR!=-1&&r2<.85){vBR=vTL;vTL=E;TL=0;BR=1;}\n"
    " else if(TR==1&&BR!=0&&BL==0&&TL!=-1&&r2<.85){vBL=vTR;vTR=E;TR=0;BL=1;}\n"
    " vec4 v=p==cTL?vTL:p==cTR?vTR:p==cBL?vBL:vBR;\n"
    " int me=p==cTL?TL:p==cTR?TR:p==cBL?BL:BR;\n"
    " if(me==-1)v=texelFetch(uS,p,0);\n"
    /* sources: top rows pour */
    " if(v.a<.5&&p.y>=S.y-2){for(int i=0;i<4;i++){if(i>=uNEmit)break;vec4 e=uEmit[i];"
    "  float x=(float(p.x)+.5)/float(S.x);if(abs(x-e.x)<e.y&&h21(gl_FragCoord.xy+uT*61.)<uRate){\n"
    "   vec3 col=uMode==0?wall(vec2(x,uRow+.15*sin(uT*.3+e.z)),0.):mix(uPal[i*2],uPal[i*2+1],h21(gl_FragCoord.xy*1.7+floor(uT*.5)));\n"
    "   v=vec4(col,1.);}}}\n"
    " if(uMouse.w>.01&&v.a<.5){vec2 m=uMouse.xy*vec2(S);if(length(vec2(p)-m)<3.+uMouse.z*6.&&h21(gl_FragCoord.xy+uT)<.5)v=vec4(uPal[5],1.);}\n"
    " o=v;}\n";

/* fills cells from the wallpaper: above `uLine` (with a ragged edge), as sand */
static const char *SAND_FILL = FS_HEAD
    "uniform float uLine,uSeed;uniform int uPattern;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;float n=vnoise(uv*vec2(9.,5.)+uSeed);bool on;\n"
    " if(uPattern==0)on=uv.y>uLine+n*.12;\n"
    " else if(uPattern==1)on=uv.y>uLine&&fract(uv.x*6.+n)<.6;\n"
    " else on=uv.y>uLine&&length((uv-.5)*vec2(uRes.x/uRes.y,1.))>.15+n*.1;\n"
    " o=on?vec4(wall(uv,0.),1.):vec4(0.);}\n";

static const char *SAND_SHOW = FS_HEAD
    "uniform sampler2D uS;uniform float uHole;\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;ivec2 S=textureSize(uS,0);ivec2 c=ivec2(uv*vec2(S));\n"
    " vec4 v=texelFetch(uS,c,0);vec4 up=texelFetch(uS,min(c+ivec2(0,1),S-1),0);\n"
    " vec3 bg=wall(uv,2.)*uHole;\n"
    " if(v.a<.5){float sh=0.;for(int i=1;i<5;i++)sh+=texelFetch(uS,clamp(c+ivec2(i,i),ivec2(0),S-1),0).a;"
    "  o=vec4(bg*(1.-sh*.08),1.);return;}\n"
    " float g=h21(vec2(c)*1.31);vec3 col=v.rgb*(.82+.3*g);\n"
    " if(up.a<.5)col*=1.18;\n"
    " vec2 f=fract(uv*vec2(S));col*=.9+.1*smoothstep(0.,.3,min(f.x,f.y));\n"
    " o=vec4(col,1.);}\n";

static void sand_fill(Sim2 *s, Gfx *g, const FrameIn *in, float line, int pattern) {
    GLuint p = s->p_fill;
    glUseProgram(p);
    for (int i = 0; i < 2; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, s->st.fbo[i]);
        glViewport(0, 0, s->st.w, s->st.h);
        common_uniforms(p, g, in, s->st.w, s->st.h);
        U1(p, "uLine", line);
        U1(p, "uSeed", rf(&s->r) * 50);
        UI(p, "uPattern", pattern);
        draw();
    }
}

static int sand_create(Sim2 *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    float cell = rr(&s->r, 2, 4) * g->rh / 768.0f;
    s->gh = (int)(g->rh / cell);
    s->gw = (int)(s->gh * s->asp);
    pair_make(&s->st, s->gw, s->gh, NULL);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, s->st.tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    s->p_step = prog(SAND_STEP);
    s->p_show = prog(SAND_SHOW);
    s->p_fill = prog(SAND_FILL);
    if (!s->p_step || !s->p_show || !s->p_fill) return -1;
    s->sand_mode = rf(&s->r) < 0.55f ? 0 : 1;
    s->mode = rf(&s->r) < 0.6f ? 0 : 1;    /* pour the wallpaper, or coloured sand */
    pal_make(&s->r, s->pal, 8);
    s->nemit = 1 + (int)(rf(&s->r) * 4);
    for (int i = 0; i < s->nemit; i++) {
        s->emit[i][0] = rf(&s->r);
        s->emit[i][1] = rr(&s->r, 0.05f, 0.2f);
        s->emit[i][2] = rf(&s->r) * 6.28f;
    }
    s->hole = rr(&s->r, 0.15f, 0.4f);
    s->phase = -1;
    snprintf(desc, dn, "sand | %s | %s | %dx%d", s->sand_mode ? "pour" : "crumble",
             s->mode ? "coloured" : "wallpaper", s->gw, s->gh);
    return 0;
}

static void sand_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    /* cycle: fill or pour for a while, let it settle, open the floor, repeat */
    float fall = s->sand_mode ? 45 : 40, drain = 14;
    if (s->phase < 0 || (s->phase == 1 && s->t - s->phase_t > drain)) {
        s->phase = 0;
        s->phase_t = s->t;
        if (s->sand_mode == 0) sand_fill(s, g, in, rr(&s->r, 0.15f, 0.5f), (int)(rf(&s->r) * 3) % 3);
    } else if (s->phase == 0 && s->t - s->phase_t > fall) {
        s->phase = 1;
        s->phase_t = s->t;
    }
    bool pouring = s->sand_mode == 1 && s->phase == 0 && s->t - s->phase_t < fall - 12;
    float emit[4][4];
    for (int i = 0; i < 4; i++) {
        emit[i][0] = fmodf(s->emit[i][0] + 0.15f * sinf(s->t * 0.11f + s->emit[i][2]) + 1, 1);
        emit[i][1] = s->emit[i][1];
        emit[i][2] = s->emit[i][2];
        emit[i][3] = 0;
    }
    float mx, my;
    mouse_uv(in, s->asp, &mx, &my);
    float rate = pouring ? 0.35f + in->audio[3] * in->react[0] * 0.5f : 0;
    if (in->beat > 0.95f && in->react[0] > 0 && s->sand_mode == 1) rate = 0.9f;
    int steps = 2;
    glUseProgram(s->p_step);
    for (int k = 0; k < steps; k++) {
        pw(&s->st);
        common_uniforms(s->p_step, g, in, s->st.w, s->st.h);
        bindt(s->p_step, "uS", 0, pr(&s->st));
        UI(s->p_step, "uFrame", s->frame++);
        U1(s->p_step, "uDrain", s->phase == 1 ? 1.0f : 0.0f);
        U1(s->p_step, "uT", s->t);
        glUniform4fv(glGetUniformLocation(s->p_step, "uWin"), 12, &in->win[0][0]);
        UI(s->p_step, "uNWin", in->react[3] > 0 ? in->nwin : 0);
        glUniform4fv(glGetUniformLocation(s->p_step, "uEmit"), 4, &emit[0][0]);
        UI(s->p_step, "uNEmit", s->nemit);
        U1(s->p_step, "uRate", rate);
        U1(s->p_step, "uRow", 0.5f + 0.3f * sinf(s->t * 0.05f));
        UI(s->p_step, "uMode", s->mode);
        upal(s->p_step, "uPal", s->pal, 8);
        U4(s->p_step, "uMouse", mx, my, in->mouse[2], in->mouse[3] * in->react[2]);
        draw();
        pswap(&s->st);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_show);
    common_uniforms(s->p_show, g, in, g->rw, g->rh);
    bindt(s->p_show, "uS", 0, pr(&s->st));
    U1(s->p_show, "uHole", s->hole);
    draw();
}

/* ======================= colliding galaxies =======================
 * Toomre & Toomre's restricted problem: two massive cores fly past each other
 * on a near-parabolic orbit, and tens of thousands of massless stars that
 * circled each core feel both. Tides pull out bridges and long tails. */

static const char *COL_COMP =
    "#version 310 es\n"
    "precision highp float;\n"
    "layout(local_size_x=256)in;\n"
    "struct P{vec4 a;vec4 b;};\n"
    "layout(std430,binding=0)buffer B{P p[];};\n"
    "uniform int uN,uSub;uniform float uDt,uEps2;uniform vec4 uC0[4];uniform vec4 uC1[4];\n"
    "vec3 acc(vec3 x,vec4 c){vec3 d=c.xyz-x;float r2=dot(d,d)+uEps2;return d*c.w/(r2*sqrt(r2));}\n"
    "void main(){uint i=gl_GlobalInvocationID.x;if(int(i)>=uN)return;\n"
    " vec3 x=p[i].a.xyz,v=p[i].b.xyz;\n"
    " for(int k=0;k<4;k++){if(k>=uSub)break;v+=(acc(x,uC0[k])+acc(x,uC1[k]))*uDt;x+=v*uDt;}\n"
    " p[i].a.xyz=x;p[i].b.xyz=v;}\n";

static const char *COL_VS =
    "#version 300 es\n"
    "precision highp float;precision highp int;\n"
    "layout(location=0)in vec4 a;layout(location=1)in vec4 b;\n"
    "uniform mat3 uView;uniform float uZoom,uAsp,uSize,uFade;uniform vec3 uCol[4];\n"
    "out vec3 vc;\n"
    "void main(){vec3 q=uView*a.xyz;vec2 s=q.xy*uZoom;s.x/=uAsp;gl_Position=vec4(s,0.,1.);gl_PointSize=uSize;\n"
    " int g=int(a.w);vc=mix(uCol[g*2],uCol[g*2+1],clamp(b.w,0.,1.))*uFade;}\n";

static const char *COL_FS =
    "#version 300 es\n"
    "precision highp float;in vec3 vc;out vec4 o;\n"
    "void main(){vec2 q=gl_PointCoord-.5;float d=length(q)*2.;float a=exp(-d*d*4.);o=vec4(vc*a,a);}\n";

static const char *COL_SHOW = FS_HEAD
    "uniform sampler2D uS;uniform vec4 uCore[2];uniform vec3 uCC[2];\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec3 t=texture(uS,uv).rgb;vec3 m=1.-exp(-t*1.3);\n"
    " vec3 c=wall(uv,3.)*.05+m;float asp=uRes.x/uRes.y;\n"
    " for(int i=0;i<2;i++){vec2 d=(uv-uCore[i].xy)*vec2(asp,1.);float r2=dot(d,d);"
    "c+=uCC[i]*(exp(-r2*3000.)*1.2+exp(-r2*250.)*.35)*uCore[i].z;}\n"
    " vec2 sq=gl_FragCoord.xy*.35;vec2 si=floor(sq);c+=step(.995,h21(si))*.5*exp(-length(fract(sq)-.5)*6.);\n"
    " o=vec4(c,1.);}\n";

static void rot3(float m[9], float ax, float ay, float az) {
    float cx = cosf(ax), sx = sinf(ax), cy = cosf(ay), sy = sinf(ay), cz = cosf(az), sz = sinf(az);
    /* Rz * Ry * Rx, column-major for GLSL */
    float r[9] = {cz * cy, sz * cy, -sy,
                  cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx,
                  cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx};
    memcpy(m, r, sizeof r);
}

static void col_init(Sim2 *s) {
    float m2 = rr(&s->r, 0.35f, 1.0f);
    s->cm[0] = 1;
    s->cm[1] = m2;
    s->eps2 = 0.0025f;
    /* parabolic encounter in the xy plane, centre of mass at rest at the origin */
    double rp = rr(&s->r, 0.5f, 1.0f), r0 = rr(&s->r, 2.4f, 3.2f), M = 1 + m2;
    /* on a parabola r = 2rp/(1+cos f): start at r0 on the incoming side */
    double cf = 2 * rp / r0 - 1, f = -acos(cf < -1 ? -1 : cf > 1 ? 1 : cf);
    double x = r0 * cos(f), y = r0 * sin(f);
    /* a little under escape speed: they pass, swing back and merge */
    double v = sqrt(2 * M / r0) * rr(&s->r, 0.72f, 0.88f);
    /* velocity direction of a parabola at true anomaly f: angle f/2 + pi/2 from... use the derivative */
    double vx = -sin(f), vy = cos(f) + 1;
    double vl = sqrt(vx * vx + vy * vy);
    vx = vx / vl * v;
    vy = vy / vl * v;
    double rel[3] = {x, y, 0}, relv[3] = {vx, vy, 0};
    for (int k = 0; k < 3; k++) {
        s->cx[0][k] = -rel[k] * m2 / M;
        s->cx[1][k] = rel[k] * 1 / M;
        s->cv[0][k] = -relv[k] * m2 / M;
        s->cv[1][k] = relv[k] * 1 / M;
    }
    float *d = malloc((size_t)s->n * 8 * sizeof(float));
    int n0 = (int)(s->n / (1 + m2 * 0.8f));
    for (int g = 0; g < 2; g++) {
        float tilt[9];
        rot3(tilt, rr(&s->r, -1.4f, 1.4f), rr(&s->r, -1.4f, 1.4f), rr(&s->r, 0, 6.28f));
        float spin = rf(&s->r) < 0.75f ? 1 : -1;   /* mostly prograde: those make the long tails */
        float rmax = g == 0 ? rr(&s->r, 0.5f, 0.8f) : rr(&s->r, 0.35f, 0.7f) * sqrtf(m2);
        int from = g == 0 ? 0 : n0, to = g == 0 ? n0 : s->n;
        for (int i = from; i < to; i++) {
            float u = rf(&s->r);
            float rad = rmax * (0.06f + 0.94f * sqrtf(u));
            float th = rf(&s->r) * 6.2831853f;
            float px = rad * cosf(th), py = rad * sinf(th), pz = rr(&s->r, -0.01f, 0.01f);
            double mm = s->cm[g], r2 = (double)rad * rad + s->eps2;
            float vc = (float)sqrt(mm * rad * rad / (r2 * sqrt(r2)));
            float vxl = -sinf(th) * vc * spin, vyl = cosf(th) * vc * spin;
            float P[3] = {px, py, pz}, V[3] = {vxl, vyl, 0}, Pw[3], Vw[3];
            for (int k = 0; k < 3; k++) {
                Pw[k] = tilt[k] * P[0] + tilt[3 + k] * P[1] + tilt[6 + k] * P[2];
                Vw[k] = tilt[k] * V[0] + tilt[3 + k] * V[1] + tilt[6 + k] * V[2];
            }
            float *q = d + (size_t)i * 8;
            q[0] = (float)s->cx[g][0] + Pw[0]; q[1] = (float)s->cx[g][1] + Pw[1]; q[2] = (float)s->cx[g][2] + Pw[2];
            q[3] = (float)g;
            q[4] = (float)s->cv[g][0] + Vw[0]; q[5] = (float)s->cv[g][1] + Vw[1]; q[6] = (float)s->cv[g][2] + Vw[2];
            q[7] = rad / rmax;
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, s->buf[0]);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)s->n * 32, d);
    free(d);
    rot3(s->view, rr(&s->r, -0.9f, 0.9f), rr(&s->r, -0.5f, 0.5f), rr(&s->r, 0, 6.28f));
    s->sim_t = 0;
    s->end_t = rr(&s->r, 16, 24);
    s->zoom = rr(&s->r, 0.42f, 0.58f);
    s->fade = 0;
    pal_make(&s->r, s->pal, 8);
    /* young blue outskirts, old golden centres */
    float warm[2][3] = {{1, .82f, .55f}, {1, .7f, .5f}}, cool[2][3] = {{.55f, .7f, 1}, {.8f, .6f, 1}};
    for (int g = 0; g < 2; g++)
        for (int k = 0; k < 3; k++) {
            s->pal[g * 2][k] = warm[g][k] * 0.6f + s->pal[g * 2][k] * 0.4f;
            s->pal[g * 2 + 1][k] = cool[g][k] * 0.7f + s->pal[g * 2 + 1][k] * 0.3f;
        }
}

static int col_create(Sim2 *s, Gfx *g, const Config *cfg, char *desc, size_t dn) {
    if (!g->es31) return -1;
    char err[4096];
    s->p_comp = gfx_program(NULL, COL_COMP, err, sizeof err);
    if (!s->p_comp) { fprintf(stderr, "mira: collision compute: %s\n", err); return -1; }
    s->p_cdraw = gfx_program(COL_VS, COL_FS, err, sizeof err);
    if (!s->p_cdraw) { fprintf(stderr, "mira: collision draw: %s\n", err); return -1; }
    s->p_fade = prog(PART_FADE);
    s->p_show = prog(COL_SHOW);
    if (!s->p_fade || !s->p_show) return -1;
    s->n = 1024 * (40 + (int)(rf(&s->r) * 40));
    glGenBuffers(1, s->buf);
    glGenVertexArrays(1, s->vao);
    glBindBuffer(GL_ARRAY_BUFFER, s->buf[0]);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s->n * 32, NULL, GL_DYNAMIC_COPY);
    glBindVertexArray(s->vao[0]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
    glBindVertexArray(g->vao);
    s->size = rr(&s->r, 2.5f, 4) * g->rh / 1536.0f * 2;
    s->decay = rr(&s->r, 0.5f, 0.75f);
    s->tscale = rr(&s->r, 0.25f, 0.4f);
    pair_make(&s->trail, g->rw / 2, g->rh / 2, NULL);
    col_init(s);
    snprintf(desc, dn, "collision | %d stars | mass ratio %.2f", s->n, s->cm[1]);
    return 0;
}

static void col_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    float bass = in->audio[0] * in->react[0];
    double h = fmin(dt, 1.0 / 20) * s->tscale * (1 + bass * 0.5 + in->energy * 0.3) / 4;
    float c0[16], c1[16];
    for (int k = 0; k < 4; k++) {
        /* cores: leapfrog, the same small steps the stars take */
        double d[3], r2 = s->eps2;
        for (int j = 0; j < 3; j++) { d[j] = s->cx[1][j] - s->cx[0][j]; r2 += d[j] * d[j]; }
        double inv = 1 / (r2 * sqrt(r2));
        for (int j = 0; j < 3; j++) {
            s->cv[0][j] += d[j] * s->cm[1] * inv * h;
            s->cv[1][j] -= d[j] * s->cm[0] * inv * h;
        }
        for (int c = 0; c < 2; c++)
            for (int j = 0; j < 3; j++) s->cx[c][j] += s->cv[c][j] * h;
        for (int j = 0; j < 3; j++) { c0[k * 4 + j] = (float)s->cx[0][j]; c1[k * 4 + j] = (float)s->cx[1][j]; }
        c0[k * 4 + 3] = (float)s->cm[0];
        c1[k * 4 + 3] = (float)s->cm[1];
    }
    s->sim_t += h * 4;
    glUseProgram(s->p_comp);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, s->buf[0]);
    UI(s->p_comp, "uN", s->n);
    UI(s->p_comp, "uSub", 4);
    U1(s->p_comp, "uDt", (float)h);
    U1(s->p_comp, "uEps2", s->eps2);
    glUniform4fv(glGetUniformLocation(s->p_comp, "uC0"), 4, c0);
    glUniform4fv(glGetUniformLocation(s->p_comp, "uC1"), 4, c1);
    glDispatchCompute((GLuint)((s->n + 255) / 256), 1, 1);
    glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);

    /* fade in at the start, out at the end, then a new encounter */
    if (s->sim_t < s->end_t) s->fade = fminf(1, s->fade + dt / 3);
    else {
        s->fade -= dt / 3;
        if (s->fade <= 0) col_init(s);
    }
    /* the camera turns slowly round the scene */
    float v[9], turn[9];
    rot3(turn, 0, s->t * 0.02f, 0);
    for (int c = 0; c < 3; c++)
        for (int rr_ = 0; rr_ < 3; rr_++) {
            float acc = 0;
            for (int k = 0; k < 3; k++) acc += s->view[k * 3 + rr_] * turn[c * 3 + k];
            v[c * 3 + rr_] = acc;
        }
    glBindVertexArray(g->vao);
    pw(&s->trail);
    glUseProgram(s->p_fade);
    U2(s->p_fade, "uRes", (float)s->trail.w, (float)s->trail.h);
    bindt(s->p_fade, "uS", 0, pr(&s->trail));
    U1(s->p_fade, "uDecay", s->decay);
    draw();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(s->p_cdraw);
    glUniformMatrix3fv(glGetUniformLocation(s->p_cdraw, "uView"), 1, GL_FALSE, v);
    U1(s->p_cdraw, "uZoom", s->zoom);
    U1(s->p_cdraw, "uAsp", s->asp);
    U1(s->p_cdraw, "uSize", s->size);
    U1(s->p_cdraw, "uFade", s->fade * 0.22f);
    upal(s->p_cdraw, "uCol", s->pal, 4);
    glBindVertexArray(s->vao[0]);
    glDrawArrays(GL_POINTS, 0, s->n);
    glDisable(GL_BLEND);
    pswap(&s->trail);
    glBindVertexArray(g->vao);

    float core[8];
    for (int c = 0; c < 2; c++) {
        float q[3];
        for (int r_ = 0; r_ < 3; r_++)
            q[r_] = v[r_] * (float)s->cx[c][0] + v[3 + r_] * (float)s->cx[c][1] + v[6 + r_] * (float)s->cx[c][2];
        core[c * 4 + 0] = q[0] * s->zoom / s->asp * 0.5f + 0.5f;
        core[c * 4 + 1] = q[1] * s->zoom * 0.5f + 0.5f;
        core[c * 4 + 2] = s->fade * (float)(c == 0 ? 1 : sqrt(s->cm[1]));
        core[c * 4 + 3] = 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[slot]);
    glViewport(0, 0, g->rw, g->rh);
    glUseProgram(s->p_show);
    common_uniforms(s->p_show, g, in, g->rw, g->rh);
    bindt(s->p_show, "uS", 0, pr(&s->trail));
    glUniform4fv(glGetUniformLocation(s->p_show, "uCore"), 2, core);
    float cc[6] = {1, .85f, .6f, 1, .78f, .55f};
    glUniform3fv(glGetUniformLocation(s->p_show, "uCC"), 2, cc);
    draw();
}

/* ======================= common ======================= */

Sim2 *sim2_create(Gfx *g, int which, uint64_t seed, const Config *cfg, char *desc, size_t dn) {
    Sim2 *s = calloc(1, sizeof *s);
    s->which = which;
    s->asp = (float)g->rw / g->rh;
    s->r.s = seed ^ 0xC0FFEE5EED5ULL;
    for (int i = 0; i < 3; i++) rn(&s->r);
    glBindVertexArray(g->vao);
    int rc = which == SIM_LENIA   ? le_create(s, g, cfg, desc, dn)
           : which == SIM_SAND    ? sand_create(s, g, cfg, desc, dn)
           : which == SIM_COLLIDE ? col_create(s, g, cfg, desc, dn)
                                  : part_create(s, g, cfg, desc, dn);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(g->vao);
    if (rc != 0) { sim2_destroy(s); return NULL; }
    return s;
}

void sim2_frame(Sim2 *s, Gfx *g, int slot, const FrameIn *in, float dt) {
    s->t += dt;
    if (s->which == SIM_LENIA) le_frame(s, g, slot, in, dt);
    else if (s->which == SIM_SAND) sand_frame(s, g, slot, in, dt);
    else if (s->which == SIM_COLLIDE) col_frame(s, g, slot, in, dt);
    else part_frame(s, g, slot, in, dt);
}

void sim2_destroy(Sim2 *s) {
    if (!s) return;
    if (s->st.tex[0]) pair_free(&s->st);
    if (s->trail.tex[0]) pair_free(&s->trail);
    if (s->mass_tex) { glDeleteTextures(1, &s->mass_tex); glDeleteFramebuffers(1, &s->mass_fbo); }
    if (s->buf[0]) glDeleteBuffers(2, s->buf);
    if (s->vao[0]) glDeleteVertexArrays(2, s->vao);
    if (s->which == SIM_COLLIDE) {
        if (s->buf[0]) glDeleteBuffers(1, s->buf);
        if (s->vao[0]) glDeleteVertexArrays(1, s->vao);
        s->buf[0] = s->vao[0] = 0;
    }
    GLuint progs[] = {s->p_step, s->p_show, s->p_mass, s->p_fill, s->p_comp, s->p_draw, s->p_fade, s->p_cdraw};
    for (size_t i = 0; i < sizeof progs / sizeof progs[0]; i++) if (progs[i]) glDeleteProgram(progs[i]);
    free(s);
}
