/*
 * The scene generator: a seed picks a family (what the picture is made of),
 * a chain of space operations (how the plane is bent before that), a colour
 * mode and a feedback mode (how frames smear into each other), and bakes the
 * numbers. Anything that should keep moving inside one scene reads one of the
 * sixteen drifting parameters P(i) instead of a baked constant.
 */
#include "gen.h"

#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- string builder ---------- */

typedef struct { char *s; size_t n, cap; } Sb;

static void sbf(Sb *b, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int k = vsnprintf(b->s + b->n, b->cap - b->n, fmt, ap);
        va_end(ap);
        if (k >= 0 && b->n + (size_t)k < b->cap) { b->n += k; return; }
        b->cap = b->cap ? b->cap * 2 : 8192;
        while (k >= 0 && b->n + (size_t)k >= b->cap) b->cap *= 2;
        b->s = realloc(b->s, b->cap);
    }
}

/* ---------- rng ---------- */

typedef struct { uint64_t s; } Rng;

static uint64_t rnext(Rng *r) {
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static float rf(Rng *r) { return (float)(rnext(r) >> 40) / 16777216.0f; }
static float rr(Rng *r, float a, float b) { return a + (b - a) * rf(r); }
static int ri(Rng *r, int a, int b) { return a + (int)(rnext(r) % (uint64_t)(b - a + 1)); }
static float rs(Rng *r) { return rf(r) < 0.5f ? -1.0f : 1.0f; }

/* next drifting parameter slot */
static _Thread_local int pk;   /* android: preview and home screen render on two threads */
static int P(void) { int k = pk; pk = (pk + 1) & 15; return k; }

/* ---------- fixed shaders ---------- */

const char *gen_vertex_src =
    "#version 300 es\n"
    "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
    "gl_Position=vec4(p*2.-1.,0.,1.);}\n";

#define NOISE_LIB \
    "float h21(vec2 p){vec3 p3=fract(vec3(p.xyx)*.1031);p3+=dot(p3,p3.yzx+33.33);return fract((p3.x+p3.y)*p3.z);}\n" \
    "float vnoise(vec2 p){vec2 i=floor(p),f=fract(p);vec2 u=f*f*(3.-2.*f);" \
    "return mix(mix(h21(i),h21(i+vec2(1,0)),u.x),mix(h21(i+vec2(0,1)),h21(i+vec2(1,1)),u.x),u.y);}\n"

const char *gen_composite_src =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 o;\n"
    "uniform sampler2D uA,uB;\n"
    "uniform float uMix,uT;\n"
    "uniform int uStyle;\n"
    NOISE_LIB
    "void main(){\n"
    " vec2 res=vec2(textureSize(uA,0));vec2 uv=gl_FragCoord.xy/res;\n"
    " vec3 a=texture(uA,uv).rgb;\n"
    " if(uMix<=0.){o=vec4(a,1.);return;}\n"
    " vec3 b=texture(uB,uv).rgb;\n"
    " vec2 q=uv-.5;q.x*=res.x/res.y;\n"
    " float n=vnoise(uv*vec2(4.,3.)+uT*.05)*.5+vnoise(uv*17.)*.12;\n"
    " if(uStyle==0)n+=length(q)*.6;\n"
    " else if(uStyle==1)n+=uv.x*.7;\n"
    " else if(uStyle==2)n+=(.5+.5*sin(atan(q.y,q.x)*3.+length(q)*6.))*.5;\n"
    " else n+=1.-length(q)*.8;\n"
    " n=clamp(n/1.35,0.,1.);\n"
    " float W=.12;float th=uMix*(1.+W)-W;\n"
    " float e=smoothstep(th,th+W,n);\n"
    " vec3 c=mix(b,a,e);\n"
    " float s=exp(-pow((n-th-W*.5)/W*3.,2.));\n"
    " c+=s*(a+b+.15)*.6;\n"
    " o=vec4(c,1.);\n"
    "}\n";

const char *gen_blit_src =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 o;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uRes;\n"
    "uniform float uOpacity,uT;\n"
    "uniform float uBright,uTint,uSpark,uFlash;\n"
    "uniform vec3 uAmbCol;\n"
    NOISE_LIB
    "void main(){\n"
    " vec2 uv=gl_FragCoord.xy/uRes;\n"
    /* four bilinear taps: a clean box filter when the render is larger than the screen;
       they close in as the guard lowers the render, so at 1:1 every pixel is its own */
    " float sc=float(textureSize(uTex,0).x)/uRes.x;\n"
    " vec2 d=.25/uRes*clamp(sc-1.,0.,1.);\n"
    " vec3 c=(texture(uTex,uv+vec2(-d.x,-d.y)).rgb+texture(uTex,uv+vec2(d.x,-d.y)).rgb\n"
    "        +texture(uTex,uv+vec2(-d.x,d.y)).rgb+texture(uTex,uv+d).rgb)*.25;\n"
    " c=max(c,0.);\n"
    /* ambilight: lean the whole picture towards the mirrored monitor's colour */
    " float l=dot(c,vec3(.299,.587,.114));float al=max(dot(uAmbCol,vec3(.299,.587,.114)),.03);\n"
    " c=mix(c,l*uAmbCol/al,clamp(uTint,0.,1.)*.75);\n"
    " c*=uBright*(1.+uFlash*.35);\n"
    " vec2 sg=floor(gl_FragCoord.xy*.5);\n"
    " c+=pow(h21(sg+floor(uT*24.)*17.),90.)*uSpark*2.5*(.3+l);\n"
    /* soft shoulder instead of a hard clip so highlights roll off */
    " c=mix(c,1.-exp(-c*1.4)*.97,smoothstep(.6,1.6,c));\n"
    " vec2 q=(uv-.5)*vec2(1.,.85);\n"
    " c*=1.-.45*smoothstep(.25,.85,length(q));\n"
    " c+=(h21(gl_FragCoord.xy+fract(uT*13.)*317.)-.5)*(1.5/255.);\n"
    " c=clamp(c,0.,1.);\n"
    " o=vec4(c*uOpacity,uOpacity);\n"
    "}\n";

/* ---------- scene prelude ---------- */

static const char *prelude =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "out vec4 o;\n"
    "uniform vec2 uRes;\n"
    "uniform float uT,uEnergy;\n"
    "uniform vec4 uP[4];\n"
    "uniform vec4 uWin[12];\n"
    "uniform vec4 uWinI[12];\n"
    "uniform int uNWin;\n"
    "uniform vec3 uPal[4];\n"
    "uniform sampler2D uPrev;\n"
    "uniform sampler2D uWall;\n"
    "uniform sampler2D uAmb;\n"
    "uniform vec4 uAudio;\n"   /* bass, mid, treble, level */
    "uniform float uBeat,uAmbW,uAmbOn,uSide;\n"
    "uniform vec4 uMouse;\n"   /* x, y in p space, click pulse, presence */
    "uniform vec4 uReact;\n"   /* bass, treble, cursor, windows */
    "#define P(i) uP[(i)>>2][(i)&3]\n"
    "const float PI=3.14159265,TAU=6.2831853;\n"
    "float ASP;\n"
    "mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,s,-s,c);}\n"
    "float h11(float p){p=fract(p*.1031);p*=p+33.33;p*=p+p;return fract(p);}\n"
    NOISE_LIB
    "vec2 h22(vec2 p){vec3 p3=fract(vec3(p.xyx)*vec3(.1031,.1030,.0973));p3+=dot(p3,p3.yzx+33.33);return fract((p3.xx+p3.yz)*p3.zy);}\n"
    "float fbm(vec2 p){float v=0.,a=.5;mat2 m=mat2(1.6,1.2,-1.2,1.6);for(int i=0;i<5;i++){v+=a*vnoise(p);p=m*p;a*=.5;}return v;}\n"
    "vec2 curl(vec2 p){float e=.1;return vec2(vnoise(p+vec2(0,e))-vnoise(p-vec2(0,e)),vnoise(p-vec2(e,0))-vnoise(p+vec2(e,0)))/(2.*e);}\n"
    "vec2 cmul(vec2 a,vec2 b){return vec2(a.x*b.x-a.y*b.y,a.x*b.y+a.y*b.x);}\n"
    "vec2 cdiv(vec2 a,vec2 b){return cmul(a,vec2(b.x,-b.y))/max(dot(b,b),1e-4);}\n"
    "vec3 hsv(vec3 c){vec3 p=abs(fract(c.xxx+vec3(1.,2./3.,1./3.))*6.-3.);return c.z*mix(vec3(1.),clamp(p-1.,0.,1.),c.y);}\n"
    "vec3 ramp(float t){t=clamp(t,0.,1.)*3.;"
    "if(t<1.)return mix(uPal[0],uPal[1],t);if(t<2.)return mix(uPal[1],uPal[2],t-1.);return mix(uPal[2],uPal[3],t-2.);}\n"
    "vec2 wc(int i){vec4 w=uWin[i];return vec2(((w.x+w.z*.5)*2.-1.)*ASP,1.-(w.y+w.w*.5)*2.);}\n"
    "vec2 ws(int i){return vec2(uWin[i].z*ASP,uWin[i].w);}\n"
    /* the wallpaper, addressed in the same centred space as p; mirrored repeat outside */
    "vec2 wuv(vec2 p){return vec2(p.x/ASP*.5+.5,.5-p.y*.5);}\n"
    /* while the mirrored monitor plays something, wall() can be that picture instead */
    "vec3 wall(vec2 p){vec2 u=wuv(p);vec3 a=texture(uWall,u).rgb;"
    "if(uAmbW>.001)a=mix(a,textureLod(uAmb,u,.5).rgb,uAmbW);return a;}\n"
    "vec3 wallb(vec2 p,float l){vec2 u=wuv(p);vec3 a=textureLod(uWall,u,l).rgb;"
    "if(uAmbW>.001)a=mix(a,textureLod(uAmb,u,max(l-2.,0.)).rgb,uAmbW);return a;}\n"
    "vec3 amb(vec2 u,float l){return uAmbOn>.5?textureLod(uAmb,u,l).rgb:textureLod(uWall,u,l+2.).rgb;}\n"
    "float luma(vec3 c){return dot(c,vec3(.299,.587,.114));}\n"
    "float ridge(vec2 p){float v=0.,a=.5;mat2 m=mat2(1.6,1.2,-1.2,1.6);"
    "for(int i=0;i<5;i++){v+=a*(1.-abs(vnoise(p)*2.-1.));p=m*p;a*=.5;}return v;}\n";

/* ---------- families ---------- */

enum {
    F_WARP, F_VORONOI, F_JULIA, F_KIFS, F_WAVES, F_GYROID, F_REPEAT,
    F_ROSE, F_TRUCHET, F_EXPR, F_RIBBONS, F_TUNNEL, F_BLOBS, F_INK,
    F_CORAL, F_STARS,
    /* families that work on the wallpaper itself; they return a colour, not a field */
    F_GLASS, F_ICE, F_HOLE, F_MELT, F_KALEI, F_MOSAIC, F_SHATTER, F_CHROMA, F_PLANET, F_SPILL,
    F_COUNT
};
/* simulations are kinds too, after the shader families */
/* new kinds go at the end, so saved seeds keep their meaning */
enum { K_SLIME = F_COUNT, K_REACTION, K_FLUID, K_LENIA, K_LIFE, K_FLOCK, K_SAND,
       K_NEBULA, K_GALAXY, K_MIRA, K_SUN, K_AURORA, K_COLLIDE,
       K_COLLAGE, K_GARDEN, K_SWEETS, K_CORRIDOR, K_COUNT };
#define F_ABSTRACT F_GLASS
static const char *family_names[F_COUNT] = {
    "warp", "voronoi", "julia", "kifs", "waves", "gyroid", "repeat",
    "rose", "truchet", "expr", "ribbons", "tunnel", "blobs", "ink",
    "coral", "stars",
    "glass", "ice", "blackhole", "melt", "kaleido-wall", "mosaic", "shatter", "chroma", "planet", "spill"
};
static const char *sim_names[K_COUNT - F_COUNT] = {"slime", "reaction", "fluid", "lenia", "life", "flock", "sand",
                                                   "nebula", "galaxy", "mira", "sun", "aurora", "collision",
                                                   "collage", "garden", "sweets", "corridor"};

static int iswall(int f) { return f >= F_GLASS && f < F_COUNT; }
static int isspace_(int f) { return f >= K_NEBULA && f <= K_AURORA; }
/* families that return a colour rather than a field to colourise */
static int islab(int f) { return f >= K_COLLAGE && f <= K_CORRIDOR; }
static int retcol(int f) { return iswall(f) || isspace_(f) || islab(f); }
static int kind_is_sim(int k) { return (k >= K_SLIME && k <= K_SAND) || k == K_COLLIDE; }

/* a sky full of stars with a few bright ones, shared by the space families */
#define SPACE_SKY \
    "vec3 sky(vec2 p,float t){vec3 s=vec3(0.);for(int l=0;l<3;l++){float sc=18.+float(l)*22.;vec2 q=p*sc+float(l)*7.1;" \
    "vec2 id=floor(q),g=fract(q)-.5;vec2 o=(h22(id)-.5)*.7;float h=h21(id+1.7);float d=length(g-o);" \
    "s+=step(.93,h)*exp(-d*d*(260.+float(l)*200.))*(.7+.3*sin(t*3.+h*50.))*mix(vec3(1.,.85,.7),vec3(.7,.8,1.),h21(id+4.));}\n" \
    " vec2 q=p*3.;vec2 id=floor(q),g=fract(q)-.5-(h22(id+9.)-.5)*.6;if(h21(id+5.)>.86){float d=length(g);" \
    "s+=vec3(1.,.95,.9)*(exp(-d*d*900.)*2.+(exp(-abs(g.x)*90.)*exp(-abs(g.y)*7.)+exp(-abs(g.y)*90.)*exp(-abs(g.x)*7.))*.25);}\n" \
    " return s;}\n"
static int is3d(int f) { return f == F_GYROID || f == F_REPEAT || f == F_PLANET; }
/* busy, high-frequency pictures: tiling or long trails turn them to mush */
static int isfine(int f) {
    return f == F_VORONOI || f == F_TRUCHET || f == F_CORAL || f == F_WAVES || f == F_STARS || f == F_WARP;
}

/* Karl Sims style random expression over x, y, r, a, t. Always bounded. */
static void expr(Sb *b, Rng *r, int depth) {
    if (depth <= 0 || (depth < 3 && rf(r) < 0.3f)) {
        switch (ri(r, 0, 6)) {
        case 0: sbf(b, "x"); break;
        case 1: sbf(b, "y"); break;
        case 2: sbf(b, "rr"); break;
        case 3: sbf(b, "aa"); break;
        case 4: sbf(b, "sin(t*%.3f+%.3f)", rr(r, 0.2f, 1.2f), rr(r, 0, 6.28f)); break;
        case 5: sbf(b, "(x*%.3f+y*%.3f)", rr(r, -2, 2), rr(r, -2, 2)); break;
        default: sbf(b, "(%.3f)", rr(r, -1, 1)); break;
        }
        return;
    }
    int d = depth - 1;
    switch (ri(r, 0, 11)) {
    case 0: sbf(b, "sin("); expr(b, r, d); sbf(b, "*%.3f+t*%.3f)", rr(r, 1.5f, 6), rr(r, -0.6f, 0.6f)); break;
    case 1: sbf(b, "cos("); expr(b, r, d); sbf(b, "*%.3f)", rr(r, 1.5f, 6)); break;
    case 2: sbf(b, "("); expr(b, r, d); sbf(b, "*"); expr(b, r, d); sbf(b, ")"); break;
    case 3: sbf(b, "(("); expr(b, r, d); sbf(b, "+"); expr(b, r, d); sbf(b, ")*.5)"); break;
    case 4: sbf(b, "abs("); expr(b, r, d); sbf(b, ")"); break;
    case 5: sbf(b, "mix("); expr(b, r, d); sbf(b, ","); expr(b, r, d); sbf(b, ",.5+.5*sin(t*%.3f))", rr(r, 0.1f, 0.5f)); break;
    case 6: sbf(b, "max("); expr(b, r, d); sbf(b, ","); expr(b, r, d); sbf(b, ")"); break;
    case 7: sbf(b, "min("); expr(b, r, d); sbf(b, ","); expr(b, r, d); sbf(b, ")"); break;
    case 8: sbf(b, "(atan("); expr(b, r, d); sbf(b, ","); expr(b, r, d); sbf(b, "+1.5)/PI)"); break;
    case 9: sbf(b, "sqrt(abs("); expr(b, r, d); sbf(b, "))"); break;
    case 10: sbf(b, "sin(length(vec2("); expr(b, r, d); sbf(b, ","); expr(b, r, d); sbf(b, "))*%.3f-t)", rr(r, 2, 8)); break;
    default: sbf(b, "tanh("); expr(b, r, d); sbf(b, "*%.3f)", rr(r, 1, 3)); break;
    }
}

/* ---------- labyrinth: paper cut-out collage worlds ---------- */

/* stop-motion paper theatre: everything is a cut-out with a paper rim and a
   drop shadow, moved on whole frames, with halftone and grain over it.
   Six palettes: bg1, bg2, then four cut-out colours. */
static const float lab_pals[6][18] = {
    {.08f, .02f, .03f, .55f, .05f, .08f, .85f, .08f, .12f, .06f, .04f, .05f, .95f, .88f, .72f, .9f, .68f, .2f},  /* crimson */
    {.98f, .78f, .85f, .75f, .92f, .88f, 1, .55f, .7f, .5f, .85f, .7f, .7f, .6f, .95f, .3f, .15f, .12f},          /* pastel */
    {.78f, .66f, .48f, .45f, .32f, .22f, .15f, .45f, .45f, .7f, .25f, .12f, .12f, .08f, .06f, .92f, .86f, .7f},    /* sepia */
    {.95f, .9f, .1f, .9f, .1f, .6f, .1f, .8f, .9f, .06f, .05f, .08f, .97f, .97f, .95f, .4f, .1f, .7f},            /* acid */
    {.05f, .07f, .2f, .25f, .35f, .7f, .95f, .85f, .4f, .9f, .3f, .4f, .95f, .95f, .98f, .3f, .8f, .85f},         /* night */
    {.2f, .3f, .15f, .6f, .7f, .4f, .8f, .15f, .2f, .95f, .9f, .75f, .1f, .12f, .08f, .95f, .6f, .7f},            /* moss */
};

#define LAB_LIB \
    "float PX,tS,FR;\n" \
    "float sdBox(vec2 p,vec2 b){vec2 d=abs(p)-b;return length(max(d,0.))+min(max(d.x,d.y),0.);}\n" \
    "float sdSeg(vec2 p,vec2 a,vec2 b){vec2 pa=p-a,ba=b-a;float h=clamp(dot(pa,ba)/dot(ba,ba),0.,1.);return length(pa-ba*h);}\n" \
    "float sdEll(vec2 p,vec2 r){return (length(p/r)-1.)*min(r.x,r.y);}\n" \
    "float dot2(vec2 v){return dot(v,v);}\n" \
    "float sdHeart(vec2 p){p.x=abs(p.x);if(p.y+p.x>1.)return sqrt(dot2(p-vec2(.25,.75)))-.35355;" \
    "return sqrt(min(dot2(p-vec2(0.,1.)),dot2(p-.5*max(p.x+p.y,0.))))*sign(p.x-p.y);}\n" \
    /* an eye blinks now and then, on whole frames */ \
    "float blink(float h){return 1.+step(.9,h21(vec2(floor(tS*1.7),h*61.)))*7.;}\n" \
    /* 0 rose 1 flower 2 star 3 heart 4 butterfly 5 eye 6 scissors 7 key 8 candy 9 lollipop 10 donut 11 clock */ \
    "float shape(vec2 p,int k,float h){float a=atan(p.y,p.x),r=length(p);\n" \
    " if(k==0)return r-.42;\n" \
    " if(k==1){float n=floor(5.+h*4.);return (r-.27-.17*abs(cos(a*n*.5)))*.75;}\n" \
    " if(k==2){float n=floor(5.+h*3.);return (r-.17-.29*pow(abs(cos(a*n*.5)),5.))*.55;}\n" \
    " if(k==3)return sdHeart(p*1.9+vec2(0.,.5))/1.9;\n" \
    " if(k==4){float fl=.25+.75*abs(sin(tS*(5.+h*4.)+h*30.));vec2 q=vec2(abs(p.x)/fl,p.y);\n" \
    "  float d=min(sdEll(rot(-.5)*(q-vec2(.2,.1)),vec2(.22,.15)),sdEll(rot(.6)*(q-vec2(.14,-.13)),vec2(.13,.09)))*fl;\n" \
    "  return min(d,sdEll(p,vec2(.035,.2)));}\n" \
    " if(k==5){p.y*=blink(h);return max(length(p-vec2(0.,-.3))-.48,length(p-vec2(0.,.3))-.48);}\n" \
    " if(k==6){float o=.15+.17*abs(sin(tS*3.+h*9.));float d=9.;\n" \
    "  for(int s=0;s<2;s++){vec2 q=rot(s==0?o:-o)*p;d=min(d,sdEll(q-vec2(.13,0.),vec2(.29,.04)));\n" \
    "   d=min(d,abs(length(q-vec2(-.27,s==0?.06:-.06))-.08)-.025);}return d;}\n" \
    " if(k==7)return min(min(abs(length(p-vec2(-.26,0.))-.1)-.04,sdBox(p-vec2(.07,0.),vec2(.25,.03))),\n" \
    "  min(sdBox(p-vec2(.27,-.07),vec2(.03,.06)),sdBox(p-vec2(.16,-.06),vec2(.025,.045))));\n" \
    " if(k==8){vec2 q=vec2(abs(p.x)-.18,p.y);return min(r-.2,max(max(-q.x,q.x-.19),abs(q.y)-(.03+q.x*.85)));}\n" \
    " if(k==9)return min(length(p-vec2(0.,.12))-.28,sdBox(p-vec2(0.,-.3),vec2(.022,.15)));\n" \
    " if(k==10)return abs(r-.26)-.14;\n" \
    " return r-.4;}\n" \
    /* what is drawn on a cut-out */ \
    "vec3 detail(vec3 c,vec2 p,int k,float h){float r=length(p),a=atan(p.y,p.x);\n" \
    " if(k==0){float s=sin(a+r*36.-h*20.);c=mix(c,c*.3,smoothstep(.5,.85,s)*smoothstep(.4,.33,r));}\n" \
    " else if(k==1){c=mix(c,CC[int(h*3.7)],smoothstep(.12,.1,r));c=mix(c,INK,smoothstep(.015,0.,abs(r-.11)));}\n" \
    " else if(k==4){vec2 q=vec2(abs(p.x),p.y);c=mix(c,PAPER,smoothstep(.055,.04,length(q-vec2(.21,.12))));\n" \
    "  c=mix(c,INK,smoothstep(.03,.02,length(q-vec2(.21,.12))));}\n" \
    " else if(k==5){p.y*=blink(h);vec2 g=(h22(vec2(floor(tS*.9+h*5.),h*99.))-.5)*vec2(.34,.1);\n" \
    "  vec2 e=p-g;float er=length(e);vec3 ir=mix(CC[int(h*3.7)],PAPER,.15)*(.75+.35*sin(atan(e.y,e.x)*24.));\n" \
    "  c=mix(PAPER,ir,smoothstep(.16,.15,er));c=mix(c,INK,smoothstep(.07,.06,er));\n" \
    "  c=mix(c,PAPER,smoothstep(.028,.018,length(e-vec2(.045,.045))));}\n" \
    " else if(k==8||k==9){vec2 q=k==9?p-vec2(0.,.12):p;float rq=length(q);\n" \
    "  float s=step(.5,fract(atan(q.y,q.x)/TAU*(k==9?1.:5.)+rq*(k==9?9.:3.)));\n" \
    "  c=mix(c,PAPER,s*step(rq,k==9?.28:.2)*.85);}\n" \
    " else if(k==10){float ic=step(abs(r-.26),.1+.025*sin(a*7.+h*9.));c=mix(c,CC[int(h*3.7)],ic);\n" \
    "  vec2 sp=vec2(a*8./TAU,r*14.);vec2 si=floor(sp);vec2 sf=fract(sp)-.5;\n" \
    "  c=mix(c,CC[int(h21(si)*3.99)],ic*step(abs((rot(h21(si+1.)*6.)*sf).x),.06)*step(abs((rot(h21(si+1.)*6.)*sf).y),.25)*step(.5,h21(si+2.)));}\n" \
    " else if(k==11){c=mix(c,PAPER,.7);for(int i=0;i<12;i++){vec2 d=vec2(cos(float(i)*.5236),sin(float(i)*.5236));\n" \
    "   c=mix(c,INK,smoothstep(.02,.008,sdSeg(p,d*.31,d*.36)));}\n" \
    "  float sg=h>.5?1.:-1.;float h1=tS*(.4+h)*sg,h2=-tS*(5.+h*9.);\n" \
    "  c=mix(c,INK,smoothstep(.025,.01,sdSeg(p,vec2(0.),vec2(sin(h1),cos(h1))*.2)));\n" \
    "  c=mix(c,CC[0],smoothstep(.016,.006,sdSeg(p,vec2(0.),vec2(sin(h2),cos(h2))*.3)));}\n" \
    " return c;}\n" \
    "vec3 pat(vec2 p,float h,vec3 a,vec3 b){int m=int(h*6.);\n" \
    " if(m==1)return mix(a,b,step(.5,fract((p.x+p.y)*7.)));\n" \
    " if(m==2)return mix(a,b,step(length(fract(p*9.)-.5),.2));\n" \
    " if(m==3){vec2 g=floor(p*6.);return mix(a,b,mod(g.x+g.y,2.));}\n" \
    " return a;}\n" \
    "float grain(vec2 p){return .92+.08*vnoise(p*uRes.y*.4)+.05*(vnoise(p*vec2(45.,4.))-.5);}\n" \
    /* lay a cut-out: shadow, white paper rim, the colour, an ink edge */ \
    "void cut(inout vec3 col,float d,float ds,vec3 fc,float rim){\n" \
    " col*=1.-.5*smoothstep(PX*4.,-PX*4.,ds-rim);\n" \
    " col=mix(col,PAPER*grain(vec2(d*9.,ds*7.)+fc.xy),smoothstep(PX,-PX,d-rim));\n" \
    " col=mix(col,fc,smoothstep(PX,-PX,d));\n" \
    " col=mix(col,INK,smoothstep(PX*1.8,PX*.3,abs(d))*.8);}\n" \
    /* an invented script: strokes between the nodes of a 3x3 grid */ \
    "float glyph(vec2 g,float s){float d=9.;\n" \
    " for(int i=0;i<4;i++){float fi=float(i);\n" \
    "  vec2 a=floor(vec2(h21(vec2(s,fi+.3)),h21(vec2(fi+.7,s)))*2.999)-1.;\n" \
    "  vec2 b=floor(vec2(h21(vec2(s+fi,7.1)),h21(vec2(9.3,s-fi)))*2.999)-1.;\n" \
    "  vec2 A=a*vec2(.26,.34),B=b*vec2(.26,.34);d=min(d,a==b?abs(length(g-A)-.09):sdSeg(g,A,B));}\n" \
    " return d;}\n" \
    "float script(vec2 p,float sz,float sd){vec2 q=p/sz;if(abs(q.y)>.5)return 0.;float cx=floor(q.x);\n" \
    " float s=h21(vec2(cx,sd));if(s<.14)return 0.;vec2 g=vec2(fract(q.x)-.5,q.y)*vec2(1.3,1.);\n" \
    " return smoothstep(.075+PX/sz,.075,glyph(g,floor(s*97.)+sd));}\n" \
    /* comic halftone in the darks, grain, a flicker per frame */ \
    "vec3 post(vec3 c,vec2 p){vec2 q=rot(.785)*p*HS;vec2 f=fract(q)-.5;float l=luma(c);\n" \
    " float dt=smoothstep(.03,-.03,length(f)-sqrt(max(1.-l*1.3,0.))*.5);\n" \
    " c=mix(c,c*(1.-dt*.65),HT);return c*grain(p)*(.95+.05*h11(FR*.13));}\n" \
    "void stopmo(){PX=2.4/uRes.y;FR=floor(uT*FPS);tS=FR/FPS*SPD;}\n"

/* one sheet of drifting cut-outs: a grid, at most one per cell, each boiling a little on every frame */
#define LAB_LAYER \
    "vec3 layer(vec3 col,vec2 p,float cs,vec2 vel,float L,float dens){\n" \
    " vec2 q=p/cs+vel*tS+vec2(L*17.3,L*5.1);vec2 id=floor(q);vec2 f=fract(q)-.5;\n" \
    " float h=h21(id+L*7.1);if(h>dens)return col;\n" \
    " float h2=h21(id+3.3+L),h3=h21(id+9.1+L);\n" \
    " vec2 o=(h22(id+L)-.5)*.18+(h22(id+FR*1.37)-.5)*.012*(1.+uBeat*uReact.x*3.);\n" \
    " float sc=(.45+.2*h2)*(1.+uAudio.x*uReact.x*.06);\n" \
    " float an=(h3-.5)*1.4+sin(tS*(.4+h2)+h*20.)*.35;\n" \
    " int k=pick(h3,L);vec2 sh=vec2(.05,-.07);\n" \
    " vec2 lp=rot(an)*(f-o)/sc,ls=rot(an)*(f-o-sh)/sc;float s=sc*cs;\n" \
    " float d=shape(lp,k,h)*s,ds=shape(ls,k,h)*s;if(min(d,ds)>.02)return col;\n" \
    " int ci=int(h2*3.99);vec3 fc=pat(lp,fract(h*7.),CC[ci],CC[(ci+1+int(h*2.99))-((ci+1+int(h*2.99))/4)*4]);\n" \
    " fc=detail(fc,lp,k,h)*grain(lp*s);cut(col,d,ds,fc,.012);return col;}\n"

static void emit_lab_head(Sb *b, Rng *r, const int *pals, int npal) {
    const float *c = lab_pals[pals[ri(r, 0, npal - 1)]];
    sbf(b, "const vec3 BG1=vec3(%.3f,%.3f,%.3f),BG2=vec3(%.3f,%.3f,%.3f);\n", c[0], c[1], c[2], c[3], c[4], c[5]);
    sbf(b, "const vec3 CC[4]=vec3[4](vec3(%.3f,%.3f,%.3f),vec3(%.3f,%.3f,%.3f),vec3(%.3f,%.3f,%.3f),vec3(%.3f,%.3f,%.3f));\n",
        c[6], c[7], c[8], c[9], c[10], c[11], c[12], c[13], c[14], c[15], c[16], c[17]);
    sbf(b, "const vec3 PAPER=vec3(.96,.93,.85),INK=vec3(.05,.04,.05);\n");
    sbf(b, "const float FPS=%.2f,SPD=%.3f,HT=%.3f,HS=%.2f;\n", rr(r, 6, 12), rr(r, 0.5f, 1.0f), rr(r, 0.2f, 0.6f),
        rr(r, 70, 130));
    sbf(b, "%s", LAB_LIB);
}

/* ---------- visitors: cut-outs that wander over any scene ---------- */

int gen_lab_palettes(void) { return 6; }
const float *gen_lab_palette(int i) { return lab_pals[i % 6]; }

const char *gen_visitor_src =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 o;\n"
    "uniform vec2 uRes;\n"
    "uniform float uT,uA,uBright;\n"
    "uniform vec3 CC[4];\n"
    "uniform vec4 uObj[8];\n"   /* x, y in p space, size, angle */
    "uniform vec4 uKnd[8];\n"   /* shape, hash */
    "uniform int uN;\n"
    "const float PI=3.14159265,TAU=6.2831853;\n"
    "mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,s,-s,c);}\n"
    "float h11(float p){p=fract(p*.1031);p*=p+33.33;p*=p+p;return fract(p);}\n"
    NOISE_LIB
    "vec2 h22(vec2 p){vec3 p3=fract(vec3(p.xyx)*vec3(.1031,.1030,.0973));p3+=dot(p3,p3.yzx+33.33);return fract((p3.xx+p3.yz)*p3.zy);}\n"
    "float luma(vec3 c){return dot(c,vec3(.299,.587,.114));}\n"
    "const vec3 PAPER=vec3(.96,.93,.85),INK=vec3(.05,.04,.05);\n"
    "const float FPS=8.,SPD=1.,HT=0.,HS=100.;\n"
    LAB_LIB
    "void over(inout vec4 acc,vec3 c,float a){acc=vec4(c*a,a)+acc*(1.-a);}\n"
    "void main(){stopmo();vec2 p=(gl_FragCoord.xy*2.-uRes)/uRes.y;vec4 acc=vec4(0.);\n"
    " for(int i=0;i<8;i++){if(i>=uN)break;vec4 ob=uObj[i];float s=ob.z;\n"
    "  if(s<=0.||length(p-ob.xy)>s*.75+.08)continue;\n"
    "  int k=int(uKnd[i].x);float h=uKnd[i].y;mat2 m=rot(ob.w);vec2 sh=vec2(.03,-.045)*(.5+s);\n"
    "  vec2 lp=m*(p-ob.xy)/s,ls=m*(p-ob.xy-sh)/s;float d=shape(lp,k,h)*s,ds=shape(ls,k,h)*s;float rim=.01;\n"
    "  int ci=int(h*3.99);vec3 fc=pat(lp,fract(h*7.),CC[ci],CC[(ci+1)%4]);fc=detail(fc,lp,k,h)*grain(lp*s);\n"
    "  over(acc,vec3(0.),.45*smoothstep(PX*4.,-PX*4.,ds-rim));\n"
    "  over(acc,PAPER*grain(vec2(d*9.,ds*7.)),smoothstep(PX,-PX,d-rim));\n"
    "  over(acc,fc,smoothstep(PX,-PX,d));\n"
    "  over(acc,INK,smoothstep(PX*1.8,PX*.3,abs(d))*.8);}\n"
    " acc.rgb*=uBright;o=acc*uA;}\n";

static void emit_family(Sb *b, Rng *r, int fam) {
    switch (fam) {
    case F_WARP: {
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;p*=%.4f;\n"
            " vec2 q=vec2(fbm(p+vec2(0.,t*.3)),fbm(p+vec2(5.2,1.3)-t*.2));\n"
            " vec2 r=vec2(fbm(p+%.4f*q+vec2(1.7,9.2)+t*.15),fbm(p+%.4f*q+vec2(8.3,2.8)-t*.12));\n"
            " float v=fbm(p+mix(%.4f,%.4f,P(%d))*r);\n"
            " return vec3(smoothstep(.15,.85,v),length(q)*.8,smoothstep(.55,.9,v)*r.x);}\n",
            rr(r, 0.08f, 0.2f), rr(r, 1.0f, 2.8f), rr(r, 2, 5), rr(r, 2, 5),
            rr(r, 1, 3), rr(r, 3.5f, 7), k);
        break;
    }
    case F_VORONOI: {
        const char *metric[] = {"length(r)", "(abs(r.x)+abs(r.y))*.75", "max(abs(r.x),abs(r.y))",
                                "max(abs(r.x)*.866+r.y*.5,-r.y)*1.1"};
        int m = ri(r, 0, 3), style = ri(r, 0, 1), k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;p*=%.4f;\n"
            " vec2 n=floor(p),f=fract(p);float d1=8.,d2=8.;vec2 id=vec2(0.);\n"
            " for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++){vec2 g=vec2(i,j);vec2 o=h22(n+g);"
            "o=.5+.5*sin(t+TAU*o);vec2 r=g+o-f;float d=%s;"
            "if(d<d1){d2=d1;d1=d;id=n+g;}else if(d<d2)d2=d;}\n"
            " float e=d2-d1;float ek=mix(%.4f,%.4f,P(%d));\n",
            rr(r, 0.3f, 0.9f), rr(r, 2.0f, 5), metric[m], rr(r, 4, 10), rr(r, 14, 40), k);
        if (style == 0)
            sbf(b, " return vec3((1.-d1*.8)*smoothstep(0.,.06,e),h21(id),exp(-e*ek*2.));}\n");
        else
            sbf(b, " return vec3(exp(-e*ek),h21(id)*.6+d1*.4,exp(-e*ek*.25)*.6);}\n");
        break;
    }
    case F_JULIA: {
        int iters = ri(r, 48, 110), k = P(), cube = rf(r) < 0.25f, ship = rf(r) < 0.15f;
        int trap = ri(r, 0, 2);
        const char *traps[] = {"length(z-vec2(%.3f,%.3f))", "abs(z.y+(%.3f))+abs(z.x)*(%.3f+.5)*.3",
                               "abs(length(z)-(%.3f+.6))+(%.3f)*0."};
        float cr = cube ? rr(r, 0.5f, 0.62f) : rr(r, 0.70f, 0.79f);
        sbf(b,
            "vec3 base(vec2 p){float a=uT*%.4f+P(%d)*TAU;\n"
            " vec2 c=%.4f*vec2(cos(a),sin(a))+vec2(%.4f,%.4f);\n"
            " vec2 z=p*%.4f;float n=0.,tr=1e9;\n"
            " for(int i=0;i<%d;i++){%s%s;tr=min(tr,",
            rr(r, 0.02f, 0.06f), k, cr, rr(r, -0.04f, 0.04f), rr(r, -0.04f, 0.04f),
            rr(r, 1.1f, 1.8f), iters,
            ship ? "z=abs(z);" : "",
            cube ? "z=cmul(cmul(z,z),z)+c" : "z=vec2(z.x*z.x-z.y*z.y,2.*z.x*z.y)+c");
        sbf(b, traps[trap], rr(r, -0.5f, 0.5f), rr(r, -0.5f, 0.5f));
        sbf(b,
            ");if(dot(z,z)>256.)break;n+=1.;}\n"
            " float sn=n-log2(log2(max(dot(z,z),1.0001)))+4.;\n"
            " float v=n>=%d.?0.:sn/%d.;\n"
            " return vec3(sqrt(clamp(v*1.4,0.,1.)),fract(sn*.04),exp(-tr*%.4f));}\n",
            iters, iters, rr(r, 4, 14));
        break;
    }
    case F_KIFS: {
        int n = ri(r, 4, 9), k = P(), shape = ri(r, 0, 2);
        const char *shapes[] = {"abs(p.y)", "abs(length(p)-.5)", "abs(max(abs(p.x),abs(p.y))-.4)"};
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float d=1e9,li=0.,s=1.,sc=%.4f;\n"
            " for(int i=0;i<%d;i++){p=abs(p)-vec2(%.4f,%.4f)*mix(.8,1.25,P(%d));"
            "p*=rot(%.4f+sin(t+float(i)*.7)*%.4f);p*=sc;s*=sc;\n"
            "  float l=%s/s;if(l<d){d=l;li=float(i);}}\n"
            " return vec3(exp(-d*%.4f),li/%d.,exp(-d*%.4f)*.55);}\n",
            rr(r, 0.1f, 0.35f), rr(r, 1.15f, 1.6f), n, rr(r, 0.2f, 0.7f), rr(r, 0.1f, 0.6f), k,
            rr(r, 0, 6.28f), rr(r, 0.05f, 0.4f), shapes[shape],
            rr(r, 60, 220), n, rr(r, 8, 25));
        break;
    }
    case F_WAVES: {
        int ns = ri(r, 3, 7), k = P();
        sbf(b,
            "vec3 base(vec2 p){float s=0.;float t=uT*%.4f;float fr=mix(%.4f,%.4f,P(%d));\n"
            " for(int i=0;i<%d;i++){float fi=float(i);vec2 c=vec2(sin(t*.3*(1.+fi*.13)+fi*2.1)*ASP,cos(t*.23*(1.+fi*.11)+fi*1.3))*%.4f;\n"
            "  float r=length(p-c);s+=sin(r*fr-t*3.+fi)/(1.+r*%.4f);}\n"
            " for(int i=0;i<12;i++){if(i>=uNWin)break;float r=length(p-wc(i));"
            "s+=uWinI[i].x*(1.+uWinI[i].w*2.)*sin(r*fr*(.7+uWinI[i].z*.6)-t*4.)/(1.+r*%.4f);}\n"
            " s/=sqrt(float(%d+uNWin));\n"
            " return vec3(.5+.5*s,.5+.5*sin(s*3.+t),pow(abs(s),4.));}\n",
            rr(r, 0.3f, 0.8f), rr(r, 10, 20), rr(r, 25, 50), k, ns, rr(r, 0.5f, 0.9f),
            rr(r, 0.5f, 3), rr(r, 0.5f, 3), ns);
        break;
    }
    case F_GYROID: {
        int k = P();
        sbf(b,
            "float map(vec3 q){q.xy*=rot(q.z*%.4f);float gs=mix(%.4f,%.4f,P(%d));"
            "float g=abs(dot(sin(q*gs),cos(q.zxy*gs)))/gs-%.4f;"
            "return max(g*.7,%.4f-length(q.xy));}\n"
            "vec3 base(vec2 p){float t=uT*%.4f;\n"
            " vec3 ro=vec3(0.,0.,t);vec3 rd=normalize(vec3(p*rot(t*.07),%.4f));\n"
            " float d=0.,gl=0.;\n"
            " for(int i=0;i<80;i++){float h=map(ro+rd*d);gl+=exp(-h*30.)*.015;if(h<.002||d>%.1f)break;d+=h;}\n"
            " vec3 q=ro+rd*d;vec2 e=vec2(.004,0.);\n"
            " vec3 n=normalize(vec3(map(q+e.xyy)-map(q-e.xyy),map(q+e.yxy)-map(q-e.yxy),map(q+e.yyx)-map(q-e.yyx)));\n"
            " float dif=clamp(dot(n,normalize(vec3(.4,.8,-.5))),0.,1.);float fre=pow(clamp(1.+dot(rd,n),0.,1.),3.);\n"
            " float fog=exp(-d*%.4f);float sh=(dif*.65+.25+fre*.7)*fog;if(d>%.1f)sh=0.;\n"
            " return vec3(clamp(sh,0.,1.),fract(q.z*.04+dot(n,vec3(.1))),clamp(gl,0.,1.));}\n",
            rr(r, 0, 0.15f) * rs(r), rr(r, 1.5f, 2.2f), rr(r, 2.6f, 4), k, rr(r, 0.03f, 0.12f),
            rr(r, 0.5f, 1.2f), rr(r, 0.4f, 1.2f), rr(r, 0.8f, 1.6f), 30.0f, rr(r, 0.08f, 0.16f), 30.0f);
        break;
    }
    case F_REPEAT: {
        const char *shapes[] = {"length(q)-%.3f", "length(max(abs(q)-vec3(%.3f),0.))-.03",
                                "length(vec2(length(q.xz)-%.3f,q.y))-.07",
                                "(abs(q.x)+abs(q.y)+abs(q.z)-%.3f)*.577"};
        int s = ri(r, 0, 3), k = P();
        float sp = rr(r, 1.6f, 2.6f);
        sbf(b, "vec3 gid;\nfloat map(vec3 q){q.xy*=rot(q.z*%.4f+uT*%.4f);float sp=%.4f;"
               "gid=floor(q/sp+.5);q-=sp*gid;q.xz*=rot(uT*%.4f+h21(gid.xy+gid.z*7.)*6.);"
               "q.xy*=rot(P(%d)*TAU);return ",
            rr(r, 0, 0.12f) * rs(r), rr(r, 0, 0.05f) * rs(r), sp, rr(r, 0.2f, 0.8f), k);
        sbf(b, shapes[s], rr(r, 0.25f, 0.45f) * sp / 1.6f);
        sbf(b,
            ";}\n"
            "vec3 base(vec2 p){float t=uT*%.4f;\n"
            " vec3 ro=vec3(%.4f,%.4f,t);vec3 rd=normalize(vec3(p,%.4f));rd.xz*=rot(sin(t*.1)*.3);\n"
            " float d=0.,gl=0.;\n"
            " for(int i=0;i<72;i++){float h=map(ro+rd*d);gl+=exp(-h*25.)*.012;if(h<.002||d>28.)break;d+=h*.9;}\n"
            " vec3 q=ro+rd*d;vec3 id=gid;vec2 e=vec2(.004,0.);\n"
            " vec3 n=normalize(vec3(map(q+e.xyy)-map(q-e.xyy),map(q+e.yxy)-map(q-e.yxy),map(q+e.yyx)-map(q-e.yyx)));\n"
            " float dif=clamp(dot(n,normalize(vec3(.5,.7,-.5))),0.,1.);float fre=pow(clamp(1.+dot(rd,n),0.,1.),4.);\n"
            " float sh=(dif*.7+.2+fre*.8)*exp(-d*%.4f);if(d>28.)sh=0.;\n"
            " return vec3(clamp(sh,0.,1.),h21(id.xy+id.z*3.1),clamp(gl,0.,1.));}\n",
            rr(r, 0.6f, 1.4f), sp * 0.5f, sp * 0.5f, rr(r, 0.9f, 1.6f), rr(r, 0.07f, 0.14f));
        break;
    }
    case F_ROSE: {
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float r=length(p),a=atan(p.y,p.x);float t=uT*%.4f;\n"
            " float v=sin(a*%d.+sin(r*%.4f-t)*%.4f)*cos(r*%.4f-t*1.3+sin(a*%d.+t*.2));\n"
            " float rings=sin(log(r+.001)*%.4f-t*2.);\n"
            " float m=v*mix(.5,1.,P(%d))+rings*%.4f;\n"
            " return vec3(.5+.5*m,fract(a/TAU+r*.2),pow(max(m,0.),6.));}\n",
            rr(r, 0.2f, 0.6f), ri(r, 2, 9), rr(r, 3, 9), rr(r, 0.5f, 2.5f), rr(r, 4, 14),
            ri(r, 1, 6), rr(r, 4, 12), k, rr(r, 0.2f, 0.6f));
        break;
    }
    case F_TRUCHET: {
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;p*=%.4f;p+=vec2(t*.4,t*.13);\n"
            " vec2 id=floor(p),g=fract(p)-.5;float fl=h21(id)>.5?1.:-1.;g.x*=fl;\n"
            " vec2 a=g-sign(g.x+g.y+1e-4)*.5;float d=abs(length(a)-.5);\n"
            " float ang=atan(a.y,a.x);float dir=mod(id.x+id.y,2.)*2.-1.;\n"
            " float flow=.5+.5*sin(ang*%d.*fl*dir-t*%.4f);\n"
            " return vec3(exp(-d*%.4f)*(.35+.65*flow),fract(h21(id+7.)*.5+t*.02),exp(-d*%.4f)*flow);}\n",
            rr(r, 0.3f, 0.9f), rr(r, 2.5f, 6), ri(r, 2, 6) * 2, rr(r, 2, 6), rr(r, 12, 40), rr(r, 3, 8));
        break;
    }
    case F_EXPR: {
        int d = ri(r, 4, 7), k = P();
        sbf(b, "vec3 base(vec2 p){float t=uT*%.4f;p*=%.4f*mix(.8,1.2,P(%d));"
               "float x=p.x,y=p.y,rr=length(p),aa=atan(p.y,p.x)/PI;\n float e1=",
            rr(r, 0.2f, 0.5f), rr(r, 1, 3), k);
        expr(b, r, d);
        sbf(b, ";\n float e2=");
        expr(b, r, d - 1);
        sbf(b, ";\n float v=.5+.5*sin(e1*%.4f);\n"
               " return vec3(v,.5+.5*sin(e2*%.4f),pow(v,10.));}\n",
            rr(r, 2, 7), rr(r, 2, 5));
        break;
    }
    case F_RIBBONS: {
        int n = ri(r, 4, 10), k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;p*=rot(%.4f);float acc=0.,hid=0.,gl=0.;\n"
            " for(int i=0;i<%d;i++){float fi=float(i)/%d.;\n"
            "  float y=(fi-.5)*%.4f+(fbm(vec2(p.x*%.4f+fi*7.,t*.3+fi*3.))-.5)*mix(%.4f,%.4f,P(%d));\n"
            "  float d=abs(p.y-y);float g=exp(-d*%.4f)*(.55+.45*sin(p.x*%.4f+t*2.+fi*9.));\n"
            "  acc+=g;hid+=g*fi;gl+=exp(-d*%.4f)*.12;}\n"
            " return vec3(clamp(acc,0.,1.),hid/max(acc,1e-3),clamp(gl,0.,1.));}\n",
            rr(r, 0.3f, 0.8f), rr(r, -0.6f, 0.6f), n, n, rr(r, 0.6f, 1.6f), rr(r, 0.5f, 1.5f),
            rr(r, 0.8f, 1.5f), rr(r, 2, 3.5f), k, rr(r, 25, 70), rr(r, 2, 6), rr(r, 3, 7));
        break;
    }
    case F_TUNNEL: {
        int pat = ri(r, 0, 3), k = P();
        const char *pats[] = {
            "step(.5,fract(tu.x))*step(.5,fract(tu.y))+step(fract(tu.x),.5)*step(fract(tu.y),.5)",
            "smoothstep(.2,.8,.5+.5*sin(tu.x*TAU+sin(tu.y*TAU)*2.))",
            "fbm(tu*vec2(2.,1.))",
            "exp(-abs(fract(tu.y)-.5)*12.)+exp(-abs(fract(tu.x)-.5)*12.)"};
        sbf(b,
            "vec3 base(vec2 p){float r=length(p),a=atan(p.y,p.x);float t=uT*%.4f;\n"
            " vec2 tu=vec2(a/TAU*%d.+t*%.4f+P(%d),%.4f/(r+.03)+t);\n"
            " float pat=%s;\n"
            " float fade=smoothstep(0.,.7,r);\n"
            " return vec3(clamp(pat,0.,1.)*fade,fract(tu.y*.1),exp(-r*5.));}\n",
            rr(r, 0.5f, 1.4f), ri(r, 2, 8), rr(r, -0.1f, 0.1f), k, rr(r, 0.3f, 0.9f), pats[pat]);
        break;
    }
    case F_BLOBS: {
        int n = ri(r, 4, 10), k = P();
        sbf(b,
            "vec3 base(vec2 p){float f=0.;float t=uT*%.4f;\n"
            " for(int i=0;i<%d;i++){float fi=float(i);vec2 c=vec2(sin(t*(.3+fi*.07)+fi*1.7)*ASP*.8,cos(t*(.27+fi*.05)+fi*2.9)*.8);"
            "float R=.1+.08*h11(fi*3.1);f+=R*R/(dot(p-c,p-c)+1e-3);}\n"
            " for(int i=0;i<12;i++){if(i>=uNWin)break;vec2 d=p-wc(i);vec2 s=ws(i)*.5;"
            "float R=(s.x+s.y)*.3*uWinI[i].x*(1.+uWinI[i].w);f+=R*R/(dot(d,d)+1e-3);}\n"
            " float th=mix(%.4f,%.4f,P(%d));float v=smoothstep(.85,1.15,f*th);\n"
            " float lines=.5+.5*cos(f*%.4f);\n"
            " return vec3(mix(lines*.3,1.,v),fract(f*.08),exp(-abs(f*th-1.)*5.));}\n",
            rr(r, 0.2f, 0.6f), n, rr(r, 0.7f, 1.0f), rr(r, 1.1f, 1.6f), k, rr(r, 6, 18));
        break;
    }
    case F_INK: {
        int n = ri(r, 3, 8);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float v=0.,hid=0.;\n"
            " for(int i=0;i<%d;i++){float fi=float(i);vec2 c=vec2(sin(t*(.5+fi*.13)+fi*4.)*ASP*.75,cos(t*(.41+fi*.11)+fi*2.)*.75);"
            "float d=length(p-c);float g=exp(-d*d*%.4f);v+=g;hid+=g*fi/%d.;}\n"
            " for(int i=0;i<12;i++){if(i>=uNWin)break;float d=length(p-wc(i));"
            "float g=exp(-d*d*%.4f)*uWinI[i].x*(.3+uWinI[i].w*1.5+uWinI[i].y*.4);v+=g;hid+=g*uWinI[i].z;}\n"
            " return vec3(clamp(v,0.,1.),hid/max(v,1e-3),clamp(v*v,0.,1.));}\n",
            rr(r, 0.4f, 1.0f), n, rr(r, 18, 60), n, rr(r, 14, 40));
        break;
    }
    case F_CORAL: {
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float sc=%.4f;\n"
            " float n=fbm(p*sc+vec2(t*.1,-t*.07));float n2=fbm(p*sc*2.3-t*.05+3.);\n"
            " float s=sin(n*mix(%.4f,%.4f,P(%d))+n2*3.+t);\n"
            " float v=smoothstep(-%.4f,%.4f,s);\n"
            " return vec3(v,n,pow(1.-abs(s),6.));}\n",
            rr(r, 0.2f, 0.5f), rr(r, 0.8f, 2.0f), rr(r, 10, 20), rr(r, 22, 38), k,
            0.15f, rr(r, 0.05f, 0.35f));
        break;
    }
    case F_GLASS: {
        /* the wallpaper under a sheet of moving water; windows drop rings into it */
        int k = P();
        int src = ri(r, 0, 2);
        const char *field[] = {
            "fbm(p*%.4f+vec2(t*.2,-t*.15))",
            "(sin(p.x*%.4f+t+sin(p.y*3.+t*.7))*.5+.5)*.6+fbm(p*2.+t*.1)*.4",
            "abs(sin(fbm(p*%.4f+t*.05)*12.-t))*.5"};
        sbf(b, "float hgt(vec2 p){float t=uT*%.4f;float h=", rr(r, 0.3f, 0.8f));
        sbf(b, field[src], rr(r, 1.2f, 3.5f));
        sbf(b,
            ";\n for(int i=0;i<12;i++){if(i>=uNWin)break;float d=length(p-wc(i));"
            "h+=sin(d*%.4f-t*5.)*exp(-d*2.5)*uWinI[i].x*(.25+uWinI[i].w*1.2+uWinI[i].y*.3)*.12;}\n"
            " return h*mix(.6,1.4,P(%d))*(1.+uAudio.x*uReact.x*.8);}\n"
            "vec3 base(vec2 p){vec2 e=vec2(.003,0.);float h=hgt(p);\n"
            " vec2 g=vec2(hgt(p+e.xy)-h,hgt(p+e.yx)-h)/e.x;\n"
            " float rf=%.4f;float ca=%.4f;\n"
            " vec3 c=vec3(wall(p-g*rf*(1.-ca)).r,wall(p-g*rf).g,wall(p-g*rf*(1.+ca)).b);\n"
            " vec3 n=normalize(vec3(-g*%.4f,1.));vec3 l=normalize(vec3(.35,.6,.75));\n"
            " float sp=pow(max(dot(reflect(-l,n),vec3(0.,0.,1.)),0.),%.1f);\n"
            " float caus=pow(clamp(1.-length(g)*%.4f,0.,1.),6.);\n"
            " return c*(.82+.28*dot(n,l))+sp*%.4f+caus*c*%.4f;}\n",
            rr(r, 18, 40), k, rr(r, 0.02f, 0.06f), rr(r, 0, 0.25f), rr(r, 0.3f, 0.8f),
            rr(r, 30, 120), rr(r, 0.2f, 0.6f), rr(r, 0.3f, 0.9f), rr(r, 0, 0.35f));
        break;
    }
    case F_ICE: {
        /* frozen wallpaper: refracting facets, frost that grows and recedes, cracks, glints */
        int k = P(), k2 = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;vec2 q=p*%.4f;\n"
            " vec2 n=floor(q),f=fract(q);float d1=8.,d2=8.;vec2 id=vec2(0.),cc=vec2(0.);\n"
            " for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++){vec2 g=vec2(i,j);vec2 o=h22(n+g);"
            "o=.5+.38*sin(t*.15+TAU*o);vec2 rr=g+o-f;float d=length(rr);"
            "if(d<d1){d2=d1;d1=d;id=n+g;cc=rr;}else if(d<d2)d2=d;}\n"
            " float edge=d2-d1;\n"
            " vec2 tilt=(h22(id*1.7+3.)-.5);\n"
            " vec2 off=tilt*%.4f-cc/%.4f*%.4f;\n"
            " float grow=mix(%.4f,%.4f,P(%d))+.08*sin(t*.3);\n"
            " float fern=ridge(p*%.4f+id*.37)*.65+fbm(p*%.4f)*.45;\n"
            " float fm=smoothstep(grow-.08,grow+.08,fern);\n"
            " vec3 clear=wall(p+off);\n"
            " vec3 frost=wallb(p+off*.5,%.1f)*.75+vec3(.78,.88,1.)*.32;\n"
            " vec3 c=mix(clear,frost,fm*%.4f);\n"
            " c=c*vec3(.86,.94,1.06)+vec3(.015,.03,.06);\n"
            " c+=vec3(.75,.9,1.)*exp(-edge*%.4f)*mix(.25,.7,P(%d))*(1.+(uAudio.x+uBeat)*uReact.x);\n"
            " vec3 nn=normalize(vec3(tilt*1.4,1.));float sp=pow(max(dot(nn,normalize(vec3(.5,.6,.8))),0.),40.);\n"
            " c+=sp*.35;\n"
            " vec2 gq=p*%.4f;vec2 gi=floor(gq);float gs=h21(gi);\n"
            " float glint=step(.985,gs)*pow(.5+.5*sin(t*3.+gs*60.),12.)*exp(-length(fract(gq)-.5)*9.);\n"
            " c+=glint*vec3(1.,1.,1.)*1.5;\n"
            " return c;}\n",
            rr(r, 0.3f, 0.7f), rr(r, 2.5f, 6), rr(r, 0.02f, 0.07f), rr(r, 2.5f, 6), rr(r, 0.04f, 0.12f),
            rr(r, 0.35f, 0.55f), rr(r, 0.6f, 0.9f), k, rr(r, 3, 7), rr(r, 1.5f, 3.5f), rr(r, 2.5f, 4.5f),
            rr(r, 0.6f, 1.0f), rr(r, 25, 60), k2, rr(r, 40, 90));
        break;
    }
    case F_HOLE: {
        /* gravitational lensing: drifting masses bend the wallpaper, focused windows weigh more */
        int n = rf(r) < 0.65f ? 1 : 2, k = P();
        float tilt = rr(r, -0.6f, 0.6f);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;vec2 bend=vec2(0.);float sh=1.,ring=0.,disk=0.;\n"
            " float M0=mix(%.4f,%.4f,P(%d));\n"
            " for(int i=0;i<%d;i++){float fi=float(i);\n"
            "  vec2 c=%d==1?vec2(sin(t*.13)*.35*ASP,cos(t*.11)*.25):vec2(sin(t*(.17+fi*.05)+fi*2.4)*ASP*.55,cos(t*(.13+fi*.04)+fi*1.7)*.5);\n"
            "  float M=M0*(1.-fi*.35);vec2 d=p-c;float r2=dot(d,d)+1e-4;float r=sqrt(r2);\n"
            "  bend-=d*M/r2;float rs=sqrt(M)*.55;\n"
            "  sh*=smoothstep(rs*.97,rs*1.03,r);\n"
            "  ring+=exp(-abs(r-rs*1.5)*%.1f)*1.2+exp(-(r-rs)*6.)*.25*step(rs,r);\n"
            "  vec2 dd=rot(%.4f+fi)*d;dd.y*=%.4f;float dr=length(dd);\n"
            "  float sw=atan(dd.y,dd.x)-t*1.5+log(dr+1e-3)*3.;\n"
            "  float dk=smoothstep(rs*1.2,rs*1.7,dr)*smoothstep(rs*5.,rs*2.,dr)*(.5+.5*sin(sw*4.))*(.6+.4*fbm(vec2(sw*2.,dr*12.)));\n"
            "  disk+=dk*step(rs*1.05,r);}\n"
            " for(int i=0;i<12;i++){if(i>=uNWin)break;vec2 d=p-wc(i);float r2=dot(d,d)+1e-3;"
            "bend-=d*.004*uWinI[i].x*(1.+uWinI[i].y*2.+uWinI[i].w*3.)/r2;}\n"
            " vec3 c=wall(p+bend)*sh;\n"
            " vec3 hot=mix(vec3(1.,.45,.15),vec3(1.,.9,.75),clamp(disk,0.,1.));\n"
            " c=c*(1.-clamp(disk*%.4f,0.,.85))+hot*disk*%.4f*(1.4+uBeat*uReact.x)+vec3(1.,.9,.8)*ring*%.4f*sh;\n"
            " return c;}\n",
            rr(r, 0.4f, 0.9f), rr(r, 0.05f, 0.08f), rr(r, 0.1f, 0.16f), k, n, n,
            rr(r, 30, 60), tilt, rr(r, 3, 6), rr(r, 0.4f, 0.8f), rr(r, 0.6f, 1.0f), rr(r, 0.3f, 0.6f));
        break;
    }
    case F_MELT:
        /* the wallpaper itself, poured into the feedback loop: it flows and keeps regrowing */
        sbf(b, "vec3 base(vec2 p){return wall(p+(vec2(fbm(p*%.4f+uT*.05),fbm(p*%.4f-uT*.04+4.))-.5)*%.4f);}\n",
            rr(r, 1, 3), rr(r, 1, 3), rr(r, 0, 0.3f));
        break;
    case F_KALEI:
        /* the wallpaper seen through the op chain (forced to be strong, see gen_scene) */
        sbf(b, "vec3 base(vec2 p){vec3 c=wall(p);c+=pow(luma(c),4.)*%.4f;return c;}\n", rr(r, 0, 0.4f));
        break;
    case F_MOSAIC: {
        int style = ri(r, 0, 2), k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float sc=mix(%.4f,%.4f,P(%d));float an=%.4f;vec2 q=p*sc*rot(an);\n"
            " vec2 s=vec2(1.,1.732);vec2 a=mod(q,s)-s*.5,bq=mod(q-s*.5,s)-s*.5;\n"
            " vec2 g=dot(a,a)<dot(bq,bq)?a:bq;vec2 id=q-g;\n"
            " vec3 c=wall(id*rot(-an)/sc);float L=luma(c);\n"
            " float hd=max(dot(abs(g),normalize(vec2(1.,1.732))),abs(g.x));\n",
            rr(r, 0.4f, 1.0f), rr(r, 10, 20), rr(r, 22, 45), k, rr(r, 0, 1.0f));
        if (style == 0) /* halftone dots sized by brightness, breathing */
            sbf(b, " float R=.5*sqrt(L)*(.8+.25*sin(t+length(id)*.25))+.04;"
                   "return c*smoothstep(R,R-.06,length(g))*1.25;}\n");
        else if (style == 1) /* bevelled tiles that wave */
            sbf(b, " float w=.5+.5*sin(t*1.5-length(id)*.35);"
                   "float bev=smoothstep(.5,.38,hd);vec3 cc=c*(.75+.5*(g.y+.5)*w);"
                   "return mix(c*.15,cc,bev)+pow(1.-abs(hd-.42)*12.,8.)*.0;}\n");
        else /* glowing cells pulsing with their own brightness */
            sbf(b, " float pul=.5+.5*sin(t*2.+h21(id)*6.28);"
                   "return c*(smoothstep(.5,.3,hd)*(.6+.6*pul))+c*exp(-abs(hd-.45)*30.)*.8;}\n");
        break;
    }
    case F_SHATTER: {
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float sc=%.4f;vec2 q=p*sc;\n"
            " vec2 n=floor(q),f=fract(q);float d1=8.,d2=8.;vec2 id=vec2(0.),cpt=vec2(0.);\n"
            " for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++){vec2 g=vec2(i,j);vec2 o=h22(n+g);vec2 rr=g+o-f;float d=length(rr);"
            "if(d<d1){d2=d1;d1=d;id=n+g;cpt=n+g+o;}else if(d<d2)d2=d;}\n"
            " float e=d2-d1;float h=h21(id);\n"
            " float amt=mix(%.4f,%.4f,P(%d))*(.5+.5*sin(t*.5+h*6.28));\n"
            " vec2 ctr=cpt/sc;\n"
            " vec2 src=ctr+rot((h-.5)*amt*1.2)*(p-ctr)*(1.+amt*.15)+(h22(id+5.)-.5)*amt*.12;\n"
            " vec3 c=wall(src)*(.85+.3*h);\n"
            " c*=smoothstep(0.,%.4f,e);\n"
            " c+=vec3(1.)*exp(-e*%.4f)*.25*amt;\n"
            " return c;}\n",
            rr(r, 0.3f, 0.7f), rr(r, 2.5f, 6), rr(r, 0.1f, 0.4f), rr(r, 0.6f, 1.2f), k,
            rr(r, 0.02f, 0.06f), rr(r, 30, 80));
        break;
    }
    case F_CHROMA: {
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float a=mix(%.4f,%.4f,P(%d));float fr=%.4f;\n"
            " vec2 o1=vec2(sin(p.y*fr+t)*a,cos(p.x*fr*.7-t*.8)*a*.5);\n"
            " vec2 o2=vec2(sin(p.y*fr*1.3-t*1.1)*a,sin(p.x*fr*.9+t*.6)*a*.5);\n"
            " vec3 c=vec3(wall(p+o1).r,wall(p).g,wall(p+o2).b);\n"
            " float band=smoothstep(.97,1.,sin(p.y*%.4f+t*2.));\n"
            " c+=band*.08;\n"
            " return c*(1.+.15*sin(p.y*uRes.y*.5));}\n",
            rr(r, 0.4f, 1.0f), rr(r, 0.005f, 0.02f), rr(r, 0.03f, 0.08f), k, rr(r, 3, 9), rr(r, 2, 6));
        break;
    }
    case F_PLANET: {
        /* the wallpaper wrapped round a turning planet, over its own blurred, darkened self */
        int k = P();
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float R=mix(%.4f,%.4f,P(%d));vec2 c=vec2(%.4f,%.4f);\n"
            " vec3 bg=wallb(p*.7,%.1f)*.25;\n"
            " vec2 sq=p*14.;vec2 si=floor(sq);float st=step(.97,h21(si))*exp(-length(fract(sq)-.5)*14.)*(.6+.4*sin(t*4.+h21(si+2.)*40.));\n"
            " bg+=st;\n"
            " vec2 d=(p-c)/R;float r2=dot(d,d);\n"
            " float atm=exp(-abs(sqrt(r2)-1.)*%.1f)*smoothstep(1.35,1.,sqrt(r2));\n"
            " vec3 col=bg+vec3(.45,.65,1.)*atm*%.4f;\n"
            " if(r2<1.){vec3 n=vec3(d,sqrt(1.-r2));\n"
            "  n.xz*=rot(t*.25);n.yz*=rot(%.4f);\n"
            "  vec2 uv=vec2(atan(n.x,n.z)/PI,asin(clamp(n.y,-1.,1.))/(PI*.5));\n"
            "  vec3 sur=wall(vec2(uv.x*ASP,uv.y));\n"
            "  vec3 nv=vec3(d,sqrt(1.-r2));float lit=clamp(dot(nv,normalize(vec3(-.5,.4,.6))),0.,1.);\n"
            "  col=sur*(lit*1.1+.08)+vec3(.5,.7,1.)*pow(1.-nv.z,3.)*.6;}\n"
            " return col;}\n",
            rr(r, 0.4f, 0.9f), rr(r, 0.45f, 0.6f), rr(r, 0.65f, 0.85f), k, rr(r, -0.4f, 0.4f), rr(r, -0.1f, 0.1f),
            rr(r, 4, 6), rr(r, 6, 14), rr(r, 0.5f, 1.0f), rr(r, -0.4f, 0.4f));
        break;
    }
    case F_SPILL: {
        /* the mirrored monitor's light spilling over the bezel and fading across this one */
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;vec2 u=wuv(p);\n"
            " float e=uSide<0.?u.x:1.-u.x;\n"
            " vec3 acc=vec3(0.);float ws=0.;\n"
            " for(int i=0;i<8;i++){float fi=float(i)/8.;float d=e*(.25+fi*%.4f);\n"
            "  float wob=(fbm(vec2(u.y*3.+fi,t*.2+fi*2.))-.5)*e*%.4f;\n"
            "  vec2 su=vec2(uSide<0.?1.-d:d,.5+(u.y-.5)*(1.+e*%.4f*fi)+wob);\n"
            "  float w=1.-fi*.6;acc+=amb(su,1.5+e*%.4f+fi*1.5)*w;ws+=w;}\n"
            " vec3 c=acc/ws;\n"
            " float fall=mix(1.25,%.4f,pow(e,.7));\n"
            " float rays=.65+.35*fbm(vec2(u.y*%.4f+sin(t*.1)*2.,t*.12));\n"
            " return c*fall*rays*(1.+uAudio.w*.4);}\n",
            rr(r, 0.2f, 0.6f), rr(r, 0.8f, 1.6f), rr(r, 0.2f, 0.5f), rr(r, 0.2f, 0.8f), rr(r, 4, 7),
            rr(r, 0.15f, 0.45f), rr(r, 4, 12));
        break;
    }
    case K_NEBULA: {
        static const float pals[4][9] = {
            {.95f, .22f, .35f, .15f, .55f, .72f, 1, .9f, .75f},   /* hydrogen red and oxygen teal */
            {.9f, .58f, .25f, .2f, .45f, .65f, 1, .95f, .85f},    /* gold and blue, the pillars */
            {.25f, .42f, .95f, .6f, .4f, .92f, .9f, .95f, 1},    /* a reflection nebula */
            {.72f, .22f, .82f, .98f, .5f, .3f, 1, 1, 1},         /* violet and orange */
        };
        const float *c = pals[ri(r, 0, 3)];
        float th = rr(r, 0.42f, 0.55f);
        sbf(b, "%s", SPACE_SKY);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;p*=rot(t*.01);vec2 dr=vec2(t*.03,t*.012);\n"
            " vec3 bg=sky(p+dr*.3,uT)*.8;float tr=1.;vec3 acc=vec3(0.);\n"
            " vec2 wq=p*.9+dr;vec2 wp=(vec2(fbm(wq),fbm(wq+11.))-.5);float hu0=fbm(p*1.3+dr+21.);\n"
            " for(int i=0;i<3;i++){float z=float(i)*.33;vec2 q=p*(%.4f+z*.6)+dr*(1.+z)+vec2(z*7.,z*3.);\n"
            "  q+=(wp*rot(z*2.1)+(curl(q*1.3+z*5.)*.15))*%.4f;\n"
            "  float g=fbm(q*%.4f);float d=smoothstep(%.4f,%.4f,g);\n"
            "  float hu=hu0+(vnoise(q*2.+z*9.)-.5)*.35;\n"
            "  vec3 em=mix(vec3(%.3f,%.3f,%.3f),vec3(%.3f,%.3f,%.3f),smoothstep(.3,.7,hu));\n"
            "  em=mix(em,vec3(%.3f,%.3f,%.3f),smoothstep(.62,.9,g)*.6);\n"
            "  vec2 dq=q*2.6+40.+z;float dust=smoothstep(.5,.75,vnoise(dq)*.57+vnoise(dq*2.)*.29+vnoise(dq*4.)*.14);\n"
            "  acc+=em*d*tr*(.7-z*.1)*(1.+uAudio.x*uReact.x*.3);\n"
            "  tr*=1.-dust*%.4f;}\n"
            " return (bg*tr+acc)*%.4f;}\n",
            rr(r, 0.4f, 1.0f), rr(r, 0.7f, 1.3f), rr(r, 0.8f, 2.0f), rr(r, 1.2f, 2.2f), th, th + 0.35f,
            c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], rr(r, 0.25f, 0.5f), rr(r, 1.1f, 1.5f));
        break;
    }
    case K_GALAXY: {
        sbf(b, "%s", SPACE_SKY);
        int arms = ri(r, 2, 4);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;vec3 col=sky(p,uT)*.7;\n"
            " vec2 g=(p-vec2(%.4f,%.4f))*rot(%.4f);g.y/=%.4f;g/=%.4f;\n"
            " float r=length(g);vec2 q=g*rot(-t*%.4f/(r+.25));\n"
            " float a=atan(q.y,q.x),lr=log(r+.02);\n"
            " float arm=pow(.5+.5*cos(%d.*a-lr*%.4f),%.4f);\n"
            " float lane=pow(.5+.5*cos(%d.*a-lr*%.4f+.55),%.4f);\n"
            " float disk=exp(-r*%.4f),bul=exp(-r*r*%.4f);\n"
            " float n=fbm(q*7.),clump=pow(fbm(q*16.+3.),3.)*4.;\n"
            " col+=vec3(1.,.84,.6)*bul*1.5;\n"
            " col+=mix(vec3(.5,.62,1.),vec3(.95,.88,1.),n)*arm*disk*(.55+.7*n);\n"
            " col+=vec3(1.,.35,.55)*clump*arm*disk*.6*(1.+uAudio.z*uReact.y);\n"
            " col*=1.-lane*disk*smoothstep(.3,.7,n)*%.4f*(1.-bul);\n"
            " col+=vec3(.6,.7,1.)*disk*.07;\n"
            " return col;}\n",
            rr(r, 0.4f, 1.0f), rr(r, -0.4f, 0.4f), rr(r, -0.15f, 0.15f), rr(r, 0, 3.14f), rr(r, 0.35f, 1.0f),
            rr(r, 0.9f, 1.4f), rr(r, 0.15f, 0.4f), arms, rr(r, 2.5f, 4.5f), rr(r, 2.5f, 5), arms,
            rr(r, 2.5f, 4.5f), rr(r, 4, 8), rr(r, 2.2f, 4), rr(r, 18, 40), rr(r, 0.5f, 0.85f));
        break;
    }
    case K_MIRA: {
        /* the star itself: a pulsing red giant ploughing through space, a bow shock
           ahead of it, its tail behind, and a white dwarf feeding on it */
        sbf(b, "%s", SPACE_SKY);
        float dx = rr(r, -1, 1), dy = rr(r, -0.4f, 0.4f);
        if (fabsf(dx) < 0.4f) dx = dx < 0 ? -0.7f : 0.7f;
        float R = rr(r, 0.18f, 0.32f);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;vec3 col=sky(p,uT)*.7;\n"
            " vec2 c=vec2(%.4f,%.4f);float pu=.5+.5*sin(t*%.4f);float R=%.4f*(1.+.07*pu+uAudio.x*uReact.x*.05);\n"
            " vec2 d=p-c;float r=length(d);vec2 dir=normalize(vec2(%.4f,%.4f));\n"
            " vec2 tq=vec2(dot(d,-dir),dot(d,vec2(-dir.y,dir.x)));\n"
            " {float tx=max(tq.x,0.);float w=R*1.1+tx*%.4f;float n=fbm(vec2(tx*3.-t*.5,tq.y*5./w)+7.);\n"
            "  float tail=exp(-tq.y*tq.y/(w*w))*exp(-tx*%.4f)*(.35+n)*smoothstep(-R*.6,R*1.2,tq.x);\n"
            "  col+=vec3(.42,.58,1.)*tail*%.4f*smoothstep(R*.9,R*1.8,r);}\n"
            " float fr=dot(d,dir)/max(r,1e-3);float bs=exp(-pow((r-R*%.4f)/(R*.22),2.))*smoothstep(.1,1.,fr);\n"
            " col+=vec3(.5,.7,1.)*bs*(.4+.6*fbm(d*8.+t*.2))*.7;\n"
            " col+=mix(vec3(1.,.3,.1),vec3(1.,.5,.2),pu)*exp(-max(r-R,0.)*%.4f)*step(R,r)*.8;\n"
            " vec2 wc=c+R*%.4f*vec2(cos(t*.08+%.4f),sin(t*.08+%.4f));vec2 ab=wc-c;\n"
            " float h=clamp(dot(d,ab)/dot(ab,ab),0.,1.);vec2 nn=vec2(-ab.y,ab.x);\n"
            " float sd=length(d-ab*h-nn*sin(h*3.14)*.12*h);\n"
            " col+=vec3(1.,.55,.3)*exp(-sd*sd*1500.)*smoothstep(.3,.9,h)*%.4f;\n"
            " vec2 wd=p-wc;float wr=length(wd);col+=vec3(.75,.88,1.)*(exp(-wr*wr*5000.)*3.+exp(-wr*50.)*.35);\n"
            " if(r<R){vec3 n=vec3(d/R,sqrt(max(1.-r*r/(R*R),0.)));\n"
            "  vec2 sp=vec2(atan(n.x,n.z)+t*.04,asin(clamp(n.y,-1.,1.)));\n"
            "  float ce=fbm(sp*2.5+t*.07)*.6+fbm(sp*8.-t*.1)*.4;\n"
            "  vec3 hot=mix(vec3(.7,.1,.03),vec3(1.,.55,.22),pu);\n"
            "  col=hot*(.3+1.*ce)*pow(n.z,.55)*(1.1+pu*.6);}\n"
            " return col;}\n",
            rr(r, 0.4f, 1.0f), rr(r, -0.5f, 0.5f) - dx * 0.35f, rr(r, -0.25f, 0.25f), rr(r, 0.4f, 0.9f), R, dx, dy,
            rr(r, 0.12f, 0.3f), rr(r, 0.25f, 0.6f), rr(r, 0.9f, 1.6f), rr(r, 2.2f, 3.2f), rr(r, 10, 25),
            rr(r, 2.2f, 3.5f), rr(r, 0, 6.28f), rr(r, 0, 6.28f), rf(r) < 0.7f ? rr(r, 0.4f, 0.9f) : 0.0f);
        break;
    }
    case K_SUN: {
        static const float pals[4][6] = {
            {1, .42f, .08f, 1, .78f, .38f},     /* white light */
            {.9f, .14f, .04f, 1, .36f, .1f},    /* hydrogen alpha */
            {1, .72f, .18f, .95f, .58f, .14f},  /* ultraviolet gold */
            {.2f, .78f, .68f, .35f, .95f, .82f} /* ultraviolet teal */
        };
        int pi = ri(r, 0, 3);
        const float *c = pals[pi];
        float R = rr(r, 1.6f, 3.0f), cap = rr(r, -0.35f, 0.3f), cx = rr(r, -0.6f, 0.6f);
        sbf(b, "%s", SPACE_SKY);
        sbf(b,
            "vec2 vor(vec2 p,float t){vec2 i=floor(p),f=fract(p);float d1=8.,d2=8.;"
            "for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){vec2 g=vec2(x,y);vec2 o=h22(i+g);o=.5+.4*sin(t+o*6.28);"
            "float d=length(g+o-f);if(d<d1){d2=d1;d1=d;}else if(d<d2)d2=d;}return vec2(d1,d2);}\n"
            "vec3 base(vec2 p){float t=uT*%.4f;vec3 C1=vec3(%.3f,%.3f,%.3f),C2=vec3(%.3f,%.3f,%.3f);\n"
            " vec2 c=vec2(%.4f,%.4f);float R=%.4f;vec2 d=p-c;float r=length(d);float h=r-R;vec3 col;\n"
            " if(h>0.){float a=atan(d.y,d.x);\n"
            "  float cor=exp(-h*%.4f)*(.55+.45*fbm(vec2(a*14.,h*3.-t*.1)));\n"
            "  float pr=0.;\n",
            rr(r, 0.4f, 1.0f), c[0], c[1], c[2], c[3], c[4], c[5], cx, cap - R, R, rr(r, 3, 7));
        int np = ri(r, 1, 3);
        for (int i = 0; i < np; i++) {
            /* an arch standing on the limb: an ellipse band, frayed */
            float ac = 1.5708f + rr(r, -0.5f, 0.5f) / R * 2.0f;
            sbf(b,
                "  {float da=a-(%.4f+sin(t*.04+%.4f)*.01);float e=abs(length(vec2(da*R/%.4f,h/%.4f))-1.);"
                "pr+=exp(-e*e*%.1f)*(.3+fbm(vec2(da*R*25.,h*18.-t*.4)+%.1f))*smoothstep(-.01,.02,h);}\n",
                ac, rr(r, 0, 6), rr(r, 0.1f, 0.3f), rr(r, 0.08f, 0.3f), rr(r, 18, 40), rr(r, 0, 50));
        }
        sbf(b,
            "  col=C1*cor*.55+mix(C1,C2,.4)*pr*1.3+sky(p,uT)*.35*smoothstep(0.,.4,h);}\n"
            " else{vec2 v=vor(d*%.4f+vec2(t*.015,0.),t*.5);float lanes=smoothstep(0.,.09,v.y-v.x);\n"
            "  float gran=mix(.5,1.,lanes)*(.82+.3*(1.-v.x));\n"
            "  float mu=sqrt(max(1.-r*r/(R*R),0.));float limb=.3+.7*pow(mu,.45);\n",
            rr(r, 22, 38));
        int ns = ri(r, 0, 3);
        for (int i = 0; i < ns; i++) {
            float sx = cx + rr(r, -1.3f, 1.3f);
            sbf(b,
                "  {float sx=%.4f;float sy=c.y+sqrt(max(R*R-(sx-c.x)*(sx-c.x),0.))-%.4f;vec2 sd=p-vec2(sx,sy);"
                "float rs=%.4f;float l=length(sd);float pen=smoothstep(rs,rs*.55,l),umb=smoothstep(rs*.5,rs*.3,l);"
                "float fil=.6+.4*sin(atan(sd.y,sd.x)*40.+fbm(sd*30.)*4.);gran=mix(gran,gran*.45*fil,pen);gran=mix(gran,.07,umb);}\n",
                sx, rr(r, 0.12f, 0.6f), rr(r, 0.03f, 0.09f));
        }
        sbf(b,
            "  col=C2*gran*limb*1.35*(1.+uAudio.x*uReact.x*.15);}\n"
            " return col;}\n");
        break;
    }
    case K_AURORA: {
        static const float pals[3][6] = {
            {.15f, 1, .45f, .65f, .25f, .85f},  /* green below, violet above */
            {.2f, .95f, .6f, .95f, .25f, .35f}, /* green and red */
            {.3f, .6f, 1, .9f, .4f, .95f},      /* blue and pink */
        };
        const float *c = pals[ri(r, 0, 2)];
        float hz = rr(r, -0.75f, -0.35f);
        int lake = rf(r) < 0.5f;
        sbf(b, "%s", SPACE_SKY);
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float hz=%.4f;vec2 q=p;bool lake=%s&&p.y<hz;\n"
            " if(lake){q.y=2.*hz-p.y;q.x+=sin(p.y*70.+t*2.)*.004*(hz-p.y)*8.;}\n"
            " vec3 col=mix(vec3(.02,.03,.07),vec3(.005,.01,.03),smoothstep(hz,hz+1.4,q.y))+sky(q,uT)*.85;\n"
            " for(int i=0;i<%d;i++){float fi=float(i);\n"
            "  float b0=hz+%.4f+fi*%.4f+(fbm(vec2(q.x*%.4f+fi*3.,t*.05+fi))-.5)*.5;\n"
            "  float y=q.y-b0;if(y<-.06)continue;\n"
            "  float rays=.4+.6*fbm(vec2(q.x*%.4f+fi*7.+fbm(vec2(q.x*2.,t*.1))*2.5,t*.25));\n"
            "  float cu=exp(-max(y,0.)*%.4f)*smoothstep(-.06,.02,y)*rays;\n"
            "  float fl=.8+.2*sin(t*2.+q.x*5.+fi)+uAudio.z*uReact.y*.3;\n"
            "  vec3 cc=mix(vec3(%.3f,%.3f,%.3f),vec3(%.3f,%.3f,%.3f),smoothstep(.0,.55,y));\n"
            "  col+=cc*cu*fl*%.4f;}\n",
            rr(r, 0.4f, 1.0f), hz, lake ? "true" : "false", ri(r, 2, 4), rr(r, 0.35f, 0.7f), rr(r, 0.12f, 0.25f),
            rr(r, 0.6f, 1.6f), rr(r, 12, 30), rr(r, 2.2f, 4.5f), c[0], c[1], c[2], c[3], c[4], c[5], rr(r, 0.5f, 0.9f));
        if (lake)
            sbf(b, " if(lake)col*=.45;\n");
        else
            sbf(b, " float m=hz+.08+%.4f*ridge(vec2(p.x*%.4f,3.));if(p.y<m)col=vec3(.004,.006,.012)+col*.02;\n"
                   " else if(p.y<hz+.01)col*=.5;\n",
                rr(r, 0.1f, 0.3f), rr(r, 0.8f, 2));
        sbf(b, " return col;}\n");
        break;
    }
    case K_COLLAGE: {
        static const int pl[] = {0, 1, 2, 3, 4, 5};
        emit_lab_head(b, r, pl, 6);
        sbf(b, "int pick(float h,float L){return int(h*11.99);}\n%s", LAB_LAYER);
        int bg = ri(r, 0, 3);
        sbf(b, "vec3 base(vec2 p){stopmo();p+=(h22(vec2(FR,1.))-.5)*.004;\n"
               " vec2 c=vec2(sin(tS*.05)*.4,cos(tS*.04)*.2);vec2 d=p-c;float a=atan(d.y,d.x),r=length(d);vec3 col;\n");
        if (bg == 0) /* sunburst */
            sbf(b, " col=mix(BG1,BG2,step(.5,fract(a/TAU*%d.+tS*.03)))*(1.1-r*.35);\n", ri(r, 8, 20));
        else if (bg == 1) /* a turning, breathing checkerboard */
            sbf(b, " vec2 q=rot(tS*.03)*p*(%.3f+sin(tS*.1));q+=sin(q.yx*1.3+tS*.2)*.3;vec2 g=floor(q);\n"
                   " col=mix(BG1,BG2,mod(g.x+g.y,2.))*(1.1-r*.3);\n", rr(r, 3, 6));
        else if (bg == 2) /* a wall of writing */
            sbf(b, " col=mix(PAPER,BG2,.35)*(1.05-r*.25);float lh=%.3f;vec2 q=p+vec2(tS*.02,0.);float row=floor(q.y/lh);\n"
                   " col=mix(col,INK,script(vec2(q.x+row*.37,fract(q.y/lh)*lh-lh*.5),lh*.7,row)*.55);\n", rr(r, 0.07f, 0.12f));
        else /* a spiral to fall into */
            sbf(b, " col=mix(BG1,BG2,step(.5,fract(a/TAU*%d.+log(r+.01)*%.3f-tS*.06)));\n", ri(r, 2, 6), rr(r, 1.5f, 3));
        if (rf(r) < 0.6f) /* a great flower with an eye, slowly turning */
            sbf(b, " {float R=%.3f;vec2 q=rot(tS*.05)*(p-c)/R;vec2 qs=rot(tS*.05)*(p-c-vec2(.04,-.06))/R;\n"
                   "  cut(col,shape(q,1,.7)*R,shape(qs,1,.7)*R,pat(q,.3,CC[0],CC[1]),.015);\n"
                   "  vec2 e=(p-c)/(R*.45);cut(col,shape(e,5,.37)*R*.45,shape(e-vec2(.05,-.08),5,.37)*R*.45,detail(PAPER,e,5,.37),.01);}\n",
                rr(r, 0.4f, 0.7f));
        sbf(b, " col=layer(col,p,1.15,vec2(.05,.02),0.,%.3f);\n"
               " col=layer(col,p,.72,vec2(-.08,.03),1.,%.3f);\n"
               " col=layer(col,p,.44,vec2(.1,-.06),2.,%.3f);\n",
            rr(r, 0.35f, 0.6f), rr(r, 0.35f, 0.55f), rr(r, 0.3f, 0.5f));
        if (rf(r) < 0.6f) /* a paper banner of writing across the picture */
            sbf(b, " {vec2 q=rot(%.3f+sin(tS*.07)*.05)*(p-vec2(0.,%.3f));float d=sdBox(q,vec2(3.,.055));\n"
                   "  float ds=sdBox(q-vec2(.02,-.03),vec2(3.,.055));vec3 fc=mix(PAPER,INK,script(q+vec2(tS*.12,0.),.09,3.));\n"
                   "  cut(col,d,ds,fc,.0);}\n",
                rr(r, -0.35f, 0.35f), rr(r, -0.6f, 0.6f));
        sbf(b, " return post(col,p);}\n");
        break;
    }
    case K_GARDEN: {
        static const int pl[] = {0, 2, 5, 4};
        emit_lab_head(b, r, pl, 4);
        sbf(b, "int pick(float h,float L){return h<.75?4:(h<.9?2:5);}\n%s", LAB_LAYER);
        float sx = rr(r, -0.8f, 0.8f), sy = rr(r, 0.25f, 0.6f);
        sbf(b,
            "float vine(float x,float i){return -.55+i*.32+.13*sin(x*(1.3+i*.4)+i*2.1+sin(tS*.25+i)*.3)+.04*sin(x*4.1+i);}\n"
            "vec3 base(vec2 p){stopmo();p+=(h22(vec2(FR,1.))-.5)*.004;vec2 sun=vec2(%.3f,%.3f);vec2 d=p-sun;\n"
            " vec3 col=mix(BG2,BG1,smoothstep(-1.,1.2,p.y))*(.88+.12*step(.5,fract(atan(d.y,d.x)/TAU*%d.+tS*.01)));\n"
            " {float R=%.3f;vec2 q=rot(tS*.02)*d/R;cut(col,shape(q,%d,.5)*R,shape(q-vec2(.06,-.08),%d,.5)*R,mix(CC[3],PAPER,.4),.015);}\n"
            " {float hh=-.2+.2*fbm(vec2(p.x*1.4+7.,1.));float e=p.y-hh;cut(col,e,e+.025,mix(BG1,CC[2],.5)*.8,.01);}\n"
            " col=layer(col,p,.6,vec2(.07,.04),1.,%.3f);\n"
            " for(int i=0;i<3;i++){float fi=float(i);float cv=vine(p.x,fi);float dy=p.y-cv;\n"
            "  float u=p.x*13.;float cl=floor(u);float fx=(fract(u)-.5)/13.;float sd=mod(cl,2.)*2.-1.;float ly=dy*sd-.012;\n"
            "  float th=max(abs(fx)-.02*(1.-ly/.05),-ly)*.8;float dv=min(abs(dy)-.012,th);\n"
            "  cut(col,dv,dv+.008,CC[2]*.7,.006);\n"
            "  float RS=.42;float rc=(floor(p.x/RS+fi*.3)+.5-fi*.3)*RS;float hr=h21(vec2(floor(p.x/RS+fi*.3),fi));\n"
            "  if(hr<.75){float rr_=.18+.12*hr;vec2 rp=vec2(rc,vine(rc,fi)+(hr-.35)*.08);\n"
            "   vec2 lf=rot(1.+hr*3.)*(p-rp-vec2(rr_*.6,-rr_*.35));float dl=sdEll(lf,vec2(rr_*.45,rr_*.19));cut(col,dl,dl+.01,mix(vec3(.2,.42,.18),CC[2],.25)*(.8+.4*step(abs((rot(1.+hr*3.)*lf).y),.004)),.006);\n"
            "   vec2 q=rot(tS*.3*(hr-.35)+hr*9.)*(p-rp)/rr_;float dr=shape(q,0,hr)*rr_;\n"
            "   cut(col,dr,dr+.012,detail(CC[int(hr*1.99)],q,0,hr),.008);}}\n"
            " {float hh=-.82+.12*fbm(vec2(p.x*2.6+3.,4.))+.05*sin(p.x*9.);float e=p.y-hh;cut(col,e,e+.03,INK*1.5+CC[2]*.15,.012);}\n"
            " col=layer(col,p,.38,vec2(-.11,.06),2.,%.3f);\n"
            " return post(col,p);}\n",
            sx, sy, ri(r, 16, 32), rr(r, 0.18f, 0.32f), rf(r) < 0.5f ? 0 : 11, 0, rr(r, 0.15f, 0.3f), rr(r, 0.12f, 0.25f));
        break;
    }
    case K_SWEETS: {
        static const int pl[] = {1, 1, 3, 4};
        emit_lab_head(b, r, pl, 4);
        sbf(b, "int pick(float h,float L){int s[6]=int[6](8,9,10,3,2,1);return s[int(h*5.99)];}\n%s", LAB_LAYER);
        sbf(b,
            "vec3 base(vec2 p){stopmo();p+=(h22(vec2(FR,1.))-.5)*.004;\n"
            " vec3 col=mix(BG1,BG2,step(.5,fract((p.x+p.y)*%.3f+tS*.05)));\n"
            " vec2 dq=rot(.3)*p*%.3f+vec2(tS*.04,0.);col=mix(col,PAPER,step(length(fract(dq)-.5),.17)*.55);\n"
            " col=layer(col,p,1.,vec2(.04,-.05),0.,%.3f);\n"
            " col=layer(col,p,.62,vec2(-.07,-.03),1.,%.3f);\n"
            " {float yb=.74+.04*sin(p.x*3.+tS*.2);float w=.13;float cx=floor(p.x/w);float fx=(fract(p.x/w)-.5)*w;\n"
            "  float h=h21(vec2(cx,5.));float L=h*.38*(.55+.45*sin(tS*.2+h*6.));float hw=.026+h*.02;\n"
            "  float dd=min(yb-p.y,min(max(abs(fx)-hw,max(p.y-yb,yb-L-p.y)),length(vec2(fx,p.y-(yb-L)))-hw));\n"
            "  float fs=fx-.015;float ds=min(yb-.02-p.y,min(max(abs(fs)-hw,max(p.y+.02-yb,yb-L-p.y-.02)),length(vec2(fs,p.y+.02-(yb-L)))-hw));\n"
            "  cut(col,dd,ds,mix(PAPER,CC[0],.25),.008);}\n"
            " {float e=p.y-(-.78+.06*abs(sin(p.x*9.+tS*.1)));vec3 fc=mix(CC[1],CC[0],step(.5,fract(p.y*14.)));cut(col,e,e+.03,fc,.012);}\n"
            " col=layer(col,p,.36,vec2(.09,.05),2.,%.3f);\n"
            " return post(col,p);}\n",
            rr(r, 2.5f, 5), rr(r, 3.5f, 7), rr(r, 0.35f, 0.55f), rr(r, 0.35f, 0.5f), rr(r, 0.25f, 0.45f));
        break;
    }
    case K_CORRIDOR: {
        static const int pl[] = {0, 2, 3, 4, 5};
        emit_lab_head(b, r, pl, 5);
        sbf(b, "int pick(float h,float L){return h<.7?5:(h<.85?11:6);}\n%s", LAB_LAYER);
        int arch = ri(r, 0, 2);
        sbf(b,
            "vec3 base(vec2 p){stopmo();p+=(h22(vec2(FR,1.))-.5)*.004;\n"
            " float hz=%.3f,camh=.75,W=%.3f,H=%.3f,DZ=%.3f,tr=tS*%.3f;p*=rot(sin(tS*.13)*%.3f);\n"
            " vec2 v=p-vec2(0.,hz-.15);float a=atan(v.y,v.x),r=length(v);\n"
            " vec3 vd=mix(BG1*.25,BG2,exp(-r*1.8))*(.85+.15*step(.5,fract(a/TAU*%d.-tS*.04+log(r+.01)*.5)));vec3 col=vd;\n"
            " col=layer(col,p,.5,vec2(.03,.0),3.,%.3f);\n"
            " if(p.y<hz){float z=camh/(hz-p.y);vec2 w=vec2(p.x*z,z+tr);vec2 g=floor(w*%.3f);\n"
            "  vec3 fl=mix(CC[2],CC[1],mod(g.x+g.y,2.));col=mix(fl,col,1.-exp(-z*.18));}\n"
            " float ph=fract(tr/DZ);\n"
            " for(int i=7;i>=0;i--){float fi=float(i);float z=(fi+1.-ph)*DZ;if(z<.12)continue;float ix=floor(tr/DZ)+fi;\n"
            "  vec2 q=(p-vec2(0.,hz))*z;vec2 c=vec2(0.,-camh+H);float iw=W-.18,ih=H-.18;\n",
            rr(r, -0.1f, 0.25f), rr(r, 0.75f, 1.1f), rr(r, 0.9f, 1.3f), rr(r, 0.9f, 1.6f), rr(r, 0.5f, 1.2f),
            rr(r, 0.02f, 0.08f), ri(r, 10, 24), rr(r, 0.2f, 0.4f), rr(r, 1.2f, 2.5f));
        if (arch == 0)
            sbf(b, "  float din=sdBox(q-vec2(0.,-camh+ih),vec2(iw,ih));\n");
        else if (arch == 1)
            sbf(b, "  float din=min(sdBox(q-vec2(0.,-camh+ih*.7),vec2(iw,ih*.7)),length(q-vec2(0.,-camh+ih*1.4))-iw);\n");
        else
            sbf(b, "  float din=mod(ix,2.)<1.?sdBox(q-vec2(0.,-camh+ih),vec2(iw,ih)):"
                   "min(sdBox(q-vec2(0.,-camh+ih*.7),vec2(iw,ih*.7)),length(q-vec2(0.,-camh+ih*1.4))-iw);\n");
        sbf(b,
            "  float d=max(sdBox(q-c,vec2(W,H+.2)),-din)/z;float ds=max(sdBox(q-c-vec2(.05,-.05)*z,vec2(W,H+.2)),-din)/z;\n"
            "  if(min(d,ds)>.03)continue;\n"
            "  float hi=h21(vec2(ix,2.));vec3 fc=pat(q,hi,CC[int(hi*3.99)],CC[int(h21(vec2(ix,3.))*3.99)]);\n"
            "  if(d<0.){vec2 lq=q-vec2(0.,c.y+H+.1);fc=mix(fc,INK,script(lq+vec2(ix*3.7,0.),.16,ix)*step(abs(lq.y),.08));\n"
            "  }\n"
            "  fc=mix(fc,vd,1.-exp(-z*.16));cut(col,d,ds,fc,.01/z+.002);}\n"
            " return post(col,p);}\n");
        break;
    }
    case F_STARS:
    default: {
        sbf(b,
            "vec3 base(vec2 p){float t=uT*%.4f;float st=0.,hid=0.;p*=rot(t*%.4f);\n"
            " for(int l=0;l<6;l++){float z=fract(float(l)/6.+t*.08);float sc=mix(26.,1.2,z);"
            "vec2 q=p*sc+float(l)*13.7;vec2 id=floor(q),g=fract(q)-.5;vec2 o=h22(id)-.5;"
            "float d=length(g-o*.7);float b=step(.55,h21(id+3.));"
            "float fade=smoothstep(0.,.35,z)*smoothstep(1.,.85,z);"
            "float s=b*fade*(exp(-d*d*400./(z+.15))*1.5+exp(-d*%.4f)*.25);st+=s;hid+=s*h21(id+9.);}\n"
            " float neb=fbm(p*%.4f+t*.05);float neb2=fbm(p*%.4f-t*.03+5.);\n"
            " float v=clamp(st+pow(neb*neb2*2.,%.4f)*%.4f,0.,1.);\n"
            " return vec3(v,fract(neb2*1.3+hid*.4),clamp(st,0.,1.));}\n",
            rr(r, 0.4f, 1.0f), rr(r, -0.03f, 0.03f), rr(r, 6, 14), rr(r, 1, 2.5f), rr(r, 2, 4),
            rr(r, 1.5f, 3), rr(r, 0.4f, 1.0f));
        break;
    }
    }
}

/* ---------- space operations ---------- */

enum { O_ROT, O_KALEIDO, O_FOLD, O_INVERT, O_TWIST, O_TILE, O_SWIRL, O_FBMWARP,
       O_FISHEYE, O_MOBIUS, O_LOGPOLAR, O_MIRROR, O_COUNT };
static const char *op_names[O_COUNT] = {"rot", "kaleido", "fold", "invert", "twist", "tile",
                                        "swirl", "fbmwarp", "fisheye", "mobius", "logpolar", "mirror"};

static void emit_op(Sb *b, Rng *r, int op) {
    switch (op) {
    case O_ROT:
        sbf(b, " p*=rot(uT*%.4f+%.4f);\n", rr(r, 0.02f, 0.12f) * rs(r), rr(r, 0, 6.28f));
        break;
    case O_KALEIDO:
        sbf(b, " {float n=%d.;float a=atan(p.y,p.x)+uT*%.4f,r=length(p);a=mod(a+PI/n,TAU/n)-PI/n;a=abs(a);p=vec2(cos(a),sin(a))*r;}\n",
            ri(r, 3, 12), rr(r, -0.05f, 0.05f));
        break;
    case O_FOLD: {
        int k = P();
        sbf(b, " for(int i=0;i<%d;i++){p=abs(p)-vec2(%.4f,%.4f)*mix(.5,1.5,P(%d));p*=rot(%.4f+uT*%.4f);}\n",
            ri(r, 1, 3), rr(r, 0.1f, 0.5f), rr(r, 0.1f, 0.5f), k, rr(r, 0, 3.14f), rr(r, -0.04f, 0.04f));
        break;
    }
    case O_INVERT:
        sbf(b, " {vec2 c=vec2(sin(uT*%.4f),cos(uT*%.4f))*%.4f;vec2 d=p-c;p=c+d*%.4f/max(dot(d,d),.03);}\n",
            rr(r, 0.05f, 0.2f), rr(r, 0.05f, 0.2f), rr(r, 0.1f, 0.6f), rr(r, 0.3f, 0.8f));
        break;
    case O_TWIST: {
        int k = P();
        sbf(b, " p*=rot(length(p)*mix(%.4f,%.4f,P(%d))*sin(uT*%.4f));\n",
            rr(r, -2, 0), rr(r, 0.5f, 2.5f), k, rr(r, 0.05f, 0.2f));
        break;
    }
    case O_TILE: {
        float s = rr(r, 1.2f, 2.5f);
        sbf(b, " {vec2 id=floor(p*%.4f+.5);p=(fract(p*%.4f+.5)-.5)*2.;p*=rot(floor(h21(id)*4.)*PI*.5);}\n", s, s);
        break;
    }
    case O_SWIRL: {
        int k = P();
        sbf(b, " p+=mix(%.4f,%.4f,P(%d))*vec2(sin(p.y*%.4f+uT*%.4f),sin(p.x*%.4f-uT*%.4f));\n",
            rr(r, 0.02f, 0.1f), rr(r, 0.12f, 0.3f), k, rr(r, 1.5f, 5), rr(r, 0.2f, 0.6f), rr(r, 1.5f, 5), rr(r, 0.2f, 0.6f));
        break;
    }
    case O_FBMWARP: {
        int k = P();
        sbf(b, " p+=mix(%.4f,%.4f,P(%d))*(vec2(fbm(p*%.4f+uT*.05),fbm(p*%.4f+7.3-uT*.05))-.5);\n",
            rr(r, 0.1f, 0.4f), rr(r, 0.5f, 1.2f), k, rr(r, 0.8f, 2.5f), rr(r, 0.8f, 2.5f));
        break;
    }
    case O_FISHEYE:
        sbf(b, " p*=1.+%.4f*dot(p,p);\n", rr(r, -0.15f, 0.4f));
        break;
    case O_MOBIUS:
        sbf(b, " {vec2 bb=vec2(sin(uT*%.4f),cos(uT*%.4f))*%.4f;vec2 cc=vec2(%.4f,%.4f);"
               "p=cdiv(p+bb,cmul(cc,p)+vec2(1.,0.));}\n",
            rr(r, 0.03f, 0.12f), rr(r, 0.03f, 0.12f), rr(r, 0.1f, 0.5f), rr(r, -0.6f, 0.6f), rr(r, -0.6f, 0.6f));
        break;
    case O_LOGPOLAR:
        sbf(b, " p=vec2(log(length(p)+1e-3)*%.4f-uT*%.4f,atan(p.y,p.x)/PI*%.4f);\n",
            rr(r, 0.6f, 1.5f), rr(r, 0.05f, 0.25f) * rs(r), (float)ri(r, 1, 4));
        break;
    case O_MIRROR:
    default:
        sbf(b, " p.x=abs(p.x);\n");
        break;
    }
}

/* ---------- colour ---------- */

static void emit_color(Sb *b, Rng *r, int fam, float theme, char *desc, size_t dn) {
    /* 0 cosine, 1 theme, 2 iridescent, 3 hsv, 4 mono, 5 cosine-dark; theme modes are a spice */
    static const int weights[6] = {5, 1, 3, 4, 1, 3};
    int tot = 0, mode = 0;
    for (int i = 0; i < 6; i++) tot += weights[i];
    int pick = ri(r, 0, tot - 1);
    while (pick >= weights[mode]) pick -= weights[mode++];
    if (fam == F_STARS && mode == 4) mode = 3;
    sbf(b, "vec3 colorize(vec3 f){float t=f.x*%.4f+f.y*%.4f+uT*%.4f;vec3 c;\n",
        rr(r, 0.2f, 1.2f), rr(r, 0, 1.0f), rr(r, 0, 0.02f));
    const char *names[] = {"cosine", "theme", "iridescent", "hsv", "mono", "cosine-dark"};
    switch (mode) {
    case 0:
    case 5: {
        static const float cs[][3] = {{1, 1, 1}, {1, 1, .5f}, {2, 1, 0}, {1, .7f, .4f}, {.8f, .8f, .5f}, {1, 1, 2}};
        int ci = ri(r, 0, 5);
        sbf(b, " c=vec3(%.3f,%.3f,%.3f)+vec3(%.3f,%.3f,%.3f)*cos(TAU*(vec3(%.3f,%.3f,%.3f)*t+vec3(%.3f,%.3f,%.3f)));\n",
            rr(r, .4f, .6f), rr(r, .4f, .6f), rr(r, .4f, .6f), rr(r, .35f, .55f), rr(r, .35f, .55f), rr(r, .35f, .55f),
            cs[ci][0], cs[ci][1], cs[ci][2], rf(r), rf(r), rf(r));
        if (mode == 0) sbf(b, " c*=mix(1.,smoothstep(0.,1.,f.x)*1.4,%.3f);\n", is3d(fam) ? 1.0f : rr(r, 0.3f, 1));
        else sbf(b, " c*=pow(f.x,%.3f)*1.5;\n", rr(r, 1.2f, 2.5f));
        break;
    }
    case 1:
        sbf(b, " c=ramp(f.x)*1.2;\n");
        break;
    case 2:
        sbf(b, " c=.5+.5*cos(TAU*(t*vec3(1.,1.08,1.17)+vec3(0.,.1,.2)));c*=pow(f.x,%.3f)*1.4;\n", rr(r, 0.6f, 1.6f));
        break;
    case 3:
        sbf(b, " c=hsv(vec3(f.y*%.3f+uT*.008+%.3f,%.3f,1.))*pow(f.x,%.3f)*1.25;\n",
            rr(r, 0.2f, 0.8f), rf(r), rr(r, 0.45f, 0.85f), rr(r, 0.7f, 1.6f));
        break;
    case 4:
    default:
        sbf(b, " c=mix(uPal[0]*.4,uPal[2]*1.5,pow(f.x,%.3f))+vec3(1.)*pow(f.x,8.)*.4;\n", rr(r, 0.8f, 2));
        break;
    }
    /* glow */
    int gl = ri(r, 0, 2);
    const char *glows[] = {"uPal[2]", "(.5+.5*cos(TAU*(t+.5+vec3(0.,.33,.67))))", "vec3(1.,.95,.9)"};
    sbf(b, " c+=%s*f.z*%.3f;\n", glows[gl], is3d(fam) ? rr(r, 0.3f, 0.9f) : rr(r, 0.2f, 0.7f));
    /* contour lines */
    if (rf(r) < 0.25f && !is3d(fam) && fam != F_STARS)
        sbf(b, " c*=.7+.3*smoothstep(0.,.2,abs(fract(f.x*%d.+uT*.03)-.5)*2.);\n", ri(r, 3, 12));
    /* pull towards the wallpaper palette */
    float tm = (mode == 1 || mode == 4) ? 0 : (rf(r) < 0.5f ? 0 : rr(r, 0.05f, 0.3f)) * theme;
    sbf(b, " float l=dot(c,vec3(.299,.587,.114));c=mix(c,ramp(l)*1.25,%.3f);\n return c;}\n", tm);
    snprintf(desc, dn, "%s", names[mode]);
}

/* grading for families that already return a colour: keep the wallpaper itself */
static void emit_grade(Sb *b, Rng *r, char *desc, size_t dn) {
    float tint = rf(r) < 0.65f ? 0 : rr(r, 0.15f, 0.45f);
    sbf(b,
        "vec3 colorize(vec3 c){c=mix(vec3(luma(c)),c,%.3f);c=(c-.5)*%.3f+.5;\n"
        " vec3 tc=(vec3(.5)+vec3(.5)*cos(TAU*(luma(c)*%.3f+uT*.01+vec3(%.3f,%.3f,%.3f))))*(luma(c)*1.6+.05);\n"
        " return max(mix(c,tc,%.3f),0.);}\n",
        rr(r, 1.0f, 1.3f), rr(r, 1.0f, 1.15f), rr(r, 0.5f, 1.2f), rf(r), rf(r), rf(r), tint);
    snprintf(desc, dn, tint > 0 ? "graded+tint" : "graded");
}

/* ---------- kinds and genomes ---------- */

int gen_kind_count(void) { return K_COUNT; }
const char *gen_kind_name(int k) { return k < F_COUNT ? family_names[k] : sim_names[k - F_COUNT]; }
int gen_kind_shader_space(int k) { return isspace_(k); }
int gen_kind_cat(int k) {
    if (isspace_(k) || k == K_COLLIDE) return GEN_CAT_SPACE;
    if (islab(k)) return GEN_CAT_LAB;
    return kind_is_sim(k) ? GEN_CAT_SIM : (iswall(k) ? GEN_CAT_WALL : GEN_CAT_ABSTRACT);
}
int gen_is_sim(int k) { return kind_is_sim(k); }
int gen_sim_index(int k) { return k == K_COLLIDE ? 7 : k - F_COUNT; }
int gen_seed_kind(uint64_t s) { return (int)((s >> 58) % K_COUNT); }
uint64_t gen_seed(int kind, uint64_t bits) { return ((uint64_t)kind << 58) | (bits & ((1ULL << 58) - 1)); }

uint64_t gen_breed(uint64_t a, uint64_t b, uint64_t rnd) {
    static const uint64_t gene[4] = {0xFFFF000000000000ULL, 0x0000FFFF00000000ULL, 0x00000000FFFF0000ULL,
                                     0x000000000000FFFFULL};
    uint64_t c = 0;
    for (int i = 0; i < 4; i++) c |= (((rnd >> i) & 1) ? a : b) & gene[i];
    /* most children mutate one gene; the kind itself never mutates, only its variant */
    if (((rnd >> 8) & 3) != 0) {
        int g = (int)((rnd >> 12) % 4);
        uint64_t nb = (rnd ^ 0xA0761D6478BD642FULL) * 0x9E3779B97F4A7C15ULL;
        uint64_t m = g == 0 ? 0x03FF000000000000ULL : gene[g];
        c = (c & ~m) | (nb & m);
    }
    return c;
}

static Rng stream(uint64_t gene, uint64_t salt) {
    Rng r = {gene * 0x2545F4914F6CDD1DULL + salt * 0x9E3779B97F4A7C15ULL + 0x1234567ULL};
    for (int i = 0; i < 3; i++) rnext(&r);
    return r;
}

/* ---------- assembly ---------- */

char *gen_scene(uint64_t seed, SceneInfo *info) {
    int fam = gen_seed_kind(seed);
    if (kind_is_sim(fam)) return NULL;
    /* four independent genes, so two scenes can be crossed: shape, bending, colour, behaviour */
    Rng ra = stream(((uint64_t)fam << 10) | ((seed >> 48) & 0x3FF), 1);
    Rng rb = stream((seed >> 32) & 0xFFFF, 2);
    Rng rc = stream((seed >> 16) & 0xFFFF, 3);
    Rng rd = stream(seed & 0xFFFF, 4);
    pk = (int)(rnext(&ra) & 15);
    Sb b = {0};
    sbf(&b, "%s", prelude);

    emit_family(&b, &ra, fam);

    char cdesc[64];
    if (retcol(fam)) emit_grade(&b, &rc, cdesc, sizeof cdesc);
    else emit_color(&b, &rc, fam, 1.0f, cdesc, sizeof cdesc);

    /* how windows bend the picture: swirl, lens, ripple or a pinch */
    int wk = ri(&rd, 0, 3);
    float amt = fam == F_PLANET || fam == K_MIRA || fam == K_SUN ? 0.15f : is3d(fam) ? 0.5f : (retcol(fam) ? 0.6f : 1.0f);
    const char *wnames[] = {"swirl", "lens", "ripple", "pinch"};
    sbf(&b,
        "vec2 winWarp(vec2 p){\n"
        " for(int i=0;i<12;i++){if(i>=uNWin)break;vec2 c=wc(i);vec2 s=ws(i);vec4 I=uWinI[i];\n"
        "  vec2 d=p-c;float R=max(s.x,s.y)*.55+.1;\n"
        "  float f=exp(-dot(d,d)/(R*R))*I.x*(.45+I.y*.6+I.w*1.6)*uReact.w;\n");
    if (wk == 0)
        sbf(&b, "  p=c+rot(f*%.4f*(I.z>.5?1.:-1.))*d;}\n", rr(&rd, 0.4f, 1.6f) * amt);
    else if (wk == 1)
        sbf(&b, "  p=c+d*(1.-f*%.4f);}\n", rr(&rd, 0.2f, 0.5f) * amt);
    else if (wk == 2)
        sbf(&b, "  p+=d/(length(d)+1e-3)*sin(length(d)*%.4f-uT*%.4f)*f*%.4f;}\n",
            rr(&rd, 12, 30), rr(&rd, 2, 4), rr(&rd, 0.03f, 0.08f) * amt);
    else
        sbf(&b, "  p=c+d*(1.+f*%.4f);p=c+rot(f*%.4f)*(p-c);}\n", rr(&rd, 0.3f, 0.7f) * amt, rr(&rd, -0.4f, 0.4f) * amt);
    /* the pointer is one more hand in the picture; a click twists harder */
    sbf(&b, " if(uMouse.w>.001){vec2 d=p-uMouse.xy;float f=exp(-dot(d,d)*7.)*uMouse.w*uReact.z;"
            "p=uMouse.xy+rot(f*(%.4f+uMouse.z*4.))*d*(1.-f*.3*uMouse.z);}\n"
            " return p;}\n", rr(&rd, 0.6f, 1.4f) * (rf(&rd) < 0.5f ? 1 : -1) * (amt < 0.3f ? 0.3f : 1));

    /* ops */
    int nops;
    float u = rf(&rb);
    if (is3d(fam)) nops = u < 0.45f ? 0 : (u < 0.85f ? 1 : 2);
    else nops = u < 0.2f ? 0 : (u < 0.6f ? 1 : (u < 0.9f ? 2 : 3));
    if ((fam == F_JULIA || fam == F_KIFS || isfine(fam)) && nops > 2) nops = 2;
    /* wallpaper families mostly speak for themselves; kaleido-wall is nothing but ops */
    if (fam == F_KALEI) nops = ri(&rb, 1, 3);
    else if (fam == F_MELT) nops = rf(&rb) < 0.4f ? 1 : 0;
    else if (fam == F_PLANET || fam == F_SPILL) nops = 0;
    else if (isspace_(fam)) nops = rf(&rb) < 0.15f ? 1 : 0;
    else if (islab(fam)) nops = rf(&rb) < 0.3f ? 1 : 0;
    else if (iswall(fam)) nops = rf(&rb) < 0.2f ? 1 : 0;
    int ops[3];
    for (int i = 0; i < nops; i++) {
        int o;
        for (;;) {
            o = ri(&rb, 0, O_COUNT - 1);
            int dup = 0;
            for (int j = 0; j < i; j++) if (ops[j] == o) dup = 1;
            if (dup) continue;
            /* 3D views break under these; tile/logpolar remap the plane too hard */
            if (is3d(fam) && (o == O_TILE || o == O_LOGPOLAR || o == O_INVERT || o == O_FOLD)) continue;
            /* families that are already polar get little from a second polar remap */
            if ((fam == F_TUNNEL || fam == F_ROSE) && (o == O_LOGPOLAR)) continue;
            if (isfine(fam) && (o == O_TILE || o == O_LOGPOLAR)) continue;
            if (fam == F_KALEI && !(o == O_KALEIDO || o == O_MOBIUS || o == O_LOGPOLAR || o == O_INVERT ||
                                    o == O_FOLD || o == O_TILE || o == O_TWIST)) continue;
            if (retcol(fam) && fam != F_KALEI &&
                !(o == O_SWIRL || o == O_FBMWARP || o == O_FISHEYE || o == O_TWIST || o == O_KALEIDO)) continue;
            break;
        }
        ops[i] = o;
    }

    float zoom = is3d(fam) ? rr(&rb, 0.8f, 1.2f) : (retcol(fam) && fam != F_KALEI ? 1.0f : rr(&rb, 0.7f, 1.5f));
    sbf(&b,
        "void main(){\n"
        " ASP=uRes.x/uRes.y;\n"
        " vec2 uv=gl_FragCoord.xy/uRes;\n"
        " vec2 p=(gl_FragCoord.xy*2.-uRes)/uRes.y;\n"
        " p*=%.4f*(1.-uEnergy*.04-uBeat*uReact.x*.04);\n"
        " p=winWarp(p);\n",
        zoom);
    char odesc[96] = "";
    for (int i = 0; i < nops; i++) {
        emit_op(&b, &rb, ops[i]);
        strncat(odesc, op_names[ops[i]], sizeof odesc - strlen(odesc) - 2);
        if (i + 1 < nops) strncat(odesc, "+", sizeof odesc - strlen(odesc) - 1);
    }
    sbf(&b, " vec3 f=base(p);vec3 col=colorize(f);\n");
    /* sometimes an abstract scene lets the (equally bent) wallpaper through its dark parts */
    int wb = !retcol(fam) && rf(&rc) < 0.3f;
    if (wb)
        sbf(&b, " col=mix(wall(p)*%.3f,col,smoothstep(0.,%.3f,f.x));\n", rr(&rc, 0.5f, 0.9f), rr(&rc, 0.3f, 0.7f));

    /* feedback */
    int fbm = 0;
    float fb;
    if (fam == F_INK) { fbm = 2; fb = rr(&rd, 0.955f, 0.985f); }
    else if (fam == F_MELT) { fbm = 0; fb = rr(&rd, 0.92f, 0.975f); }
    else if (fam == F_SPILL) { fbm = 0; fb = rr(&rd, 0.5f, 0.8f); }
    else if (isspace_(fam)) { fbm = 0; fb = rr(&rd, 0, 0.25f); }
    /* stop-motion: every frame stands on its own */
    else if (islab(fam)) { fbm = 0; fb = 0; }
    else if (iswall(fam)) { fbm = 0; fb = rf(&rd) < 0.6f ? 0 : rr(&rd, 0.05f, 0.3f); }
    else if (is3d(fam)) { fbm = rf(&rd) < 0.3f ? 1 : 0; fb = rr(&rd, 0.0f, 0.35f); }
    else if (isfine(fam)) { fbm = 0; fb = rr(&rd, 0, 0.45f); }
    else {
        float x = rf(&rd);
        if (x < 0.3f) { fbm = 0; fb = rr(&rd, 0, 0.25f); }
        else if (x < 0.75f) { fbm = 0; fb = rr(&rd, 0.4f, 0.85f); }
        else { fbm = 1; fb = rr(&rd, 0.82f, 0.95f); }
    }
    float fzoom = fbm == 2 ? rr(&rd, 0.985f, 0.998f) : rr(&rd, 0.985f, 1.01f);
    sbf(&b,
        " vec2 q=uv-.5;q.x*=ASP;q=rot(%.5f)*q*%.5f;q+=%.5f*curl(q*%.4f+uT*.03);q.x/=ASP;q+=.5;\n"
        " vec3 pr=texture(uPrev,q).rgb;\n",
        rr(&rd, -0.006f, 0.006f), fzoom, (fbm == 2 || fam == F_MELT) ? rr(&rd, 0.002f, 0.006f) : rr(&rd, 0, 0.003f),
        rr(&rd, 1.5f, 5));
    if (fbm == 0) sbf(&b, " col=mix(col,pr,%.4f);\n", fb);
    else if (fbm == 1) sbf(&b, " col=max(col,pr*%.4f);\n", fb);
    else sbf(&b, " col=pr*%.4f+col*%.4f;\n", fb, rr(&rd, 0.12f, 0.3f));
    sbf(&b, " col*=1.+uEnergy*.12;\n o=vec4(clamp(col,0.,4.),1.);\n}\n");

    if (info) {
        info->seed = seed;
        snprintf(info->desc, sizeof info->desc, "%s | %s | %s%s | win:%s | fb%d %.2f", gen_kind_name(fam),
                 nops ? odesc : "-", cdesc, wb ? "+wall" : "", wnames[wk], fbm, fb);
    }
    return b.s;
}
