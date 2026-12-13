/*
 * Weather over the scenes: snow that settles on the windows of the other
 * monitor and on the bottom edge, rain streaks and drops that bend the picture
 * behind them, and storms with lightning.
 */
#define _GNU_SOURCE
#include "weather.h"
#include "simutil.h"

#include <pthread.h>
#include <time.h>
#include <unistd.h>

/* ---------- real weather, fetched in the background ---------- */

static pthread_mutex_t wx_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t wx_thread;
static bool wx_running;
static char wx_lat[32], wx_lon[32];
static Weather wx_live;
static bool wx_have;
static volatile bool wx_quit;

static double json_num(const char *s, const char *key, double def) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    /* the "current" block comes after "current_units", whose values are strings */
    const char *cur = strstr(s, "\"current\":{");
    const char *p = strstr(cur ? cur : s, pat);
    if (!p) return def;
    return strtod(p + strlen(pat), NULL);
}

static void wx_from_code(int code, Weather *w) {
    w->kind = WX_NONE;
    w->amount = 0;
    if (code >= 51 && code <= 57) { w->kind = WX_RAIN; w->amount = 0.35f; }
    else if (code == 61 || code == 80) { w->kind = WX_RAIN; w->amount = 0.55f; }
    else if (code == 63 || code == 66 || code == 81) { w->kind = WX_RAIN; w->amount = 0.8f; }
    else if (code == 65 || code == 67 || code == 82) { w->kind = WX_RAIN; w->amount = 1.0f; }
    else if (code == 71 || code == 77) { w->kind = WX_SNOW; w->amount = 0.45f; }
    else if (code == 73 || code == 85) { w->kind = WX_SNOW; w->amount = 0.75f; }
    else if (code == 75 || code == 86) { w->kind = WX_SNOW; w->amount = 1.0f; }
    else if (code >= 95) { w->kind = WX_STORM; w->amount = 1.0f; }
}

static void *wx_main(void *arg) {
    (void)arg;
    while (!wx_quit) {
        char cmd[512], buf[8192];
        pthread_mutex_lock(&wx_mu);
        snprintf(cmd, sizeof cmd,
                 "curl -s --max-time 15 'https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s"
                 "&current=weather_code,wind_speed_10m,wind_direction_10m'",
                 wx_lat, wx_lon);
        pthread_mutex_unlock(&wx_mu);
        FILE *p = popen(cmd, "r");
        size_t n = p ? fread(buf, 1, sizeof buf - 1, p) : 0;
        if (p) pclose(p);
        buf[n] = 0;
        if (n && strstr(buf, "\"weather_code\"")) {
            Weather w;
            memset(&w, 0, sizeof w);
            int code = (int)json_num(buf, "weather_code", 0);
            wx_from_code(code, &w);
            double spd = json_num(buf, "wind_speed_10m", 0), dir = json_num(buf, "wind_direction_10m", 0);
            w.wind = (float)fmax(-1, fmin(1, spd / 40.0 * sin(dir * M_PI / 180)));
            snprintf(w.what, sizeof w.what, "code %d, wind %.0f km/h", code, spd);
            pthread_mutex_lock(&wx_mu);
            wx_live = w;
            wx_have = true;
            pthread_mutex_unlock(&wx_mu);
        }
        for (int i = 0; i < 15 * 60 && !wx_quit; i++) sleep(1);
    }
    return NULL;
}

void weather_stop(void) {
    if (!wx_running) return;
    wx_quit = true;
    pthread_join(wx_thread, NULL);
    wx_running = false;
    wx_quit = false;
    wx_have = false;
}

Weather weather_now(const Config *c) {
    Weather w;
    memset(&w, 0, sizeof w);
    const char *m = c->weather_mode;
    if (!strcmp(m, "off")) { weather_stop(); return w; }
    if (!strcmp(m, "snow") || !strcmp(m, "rain") || !strcmp(m, "storm")) {
        weather_stop();
        w.kind = !strcmp(m, "snow") ? WX_SNOW : !strcmp(m, "rain") ? WX_RAIN : WX_STORM;
        w.amount = c->weather_amount;
        w.wind = c->weather_wind;
        snprintf(w.what, sizeof w.what, "%s (config)", m);
        return w;
    }
    /* auto */
    if (c->weather_online && c->weather_lat[0] && c->weather_lon[0]) {
        pthread_mutex_lock(&wx_mu);
        bool changed = strcmp(wx_lat, c->weather_lat) || strcmp(wx_lon, c->weather_lon);
        pthread_mutex_unlock(&wx_mu);
        if (changed) weather_stop();
        if (!wx_running) {
            snprintf(wx_lat, sizeof wx_lat, "%s", c->weather_lat);
            snprintf(wx_lon, sizeof wx_lon, "%s", c->weather_lon);
            wx_running = pthread_create(&wx_thread, NULL, wx_main, NULL) == 0;
        }
        pthread_mutex_lock(&wx_mu);
        bool have = wx_have;
        if (have) w = wx_live;
        pthread_mutex_unlock(&wx_mu);
        if (have) {
            w.amount *= c->weather_amount;
            return w;
        }
    } else {
        weather_stop();
    }
    /* the season: snow in winter */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (c->weather_season && (tm.tm_mon == 11 || tm.tm_mon <= 1)) {
        w.kind = WX_SNOW;
        w.amount = 0.55f * c->weather_amount;
        w.wind = c->weather_wind;
        snprintf(w.what, sizeof w.what, "winter");
    }
    return w;
}

/* ---------- drawing ---------- */

struct Overlay {
    Pair pile;
    int pw, ph;
    GLuint p_pile, p_snow, p_rain;
    float t, flash, level, bolt;
    int frame;
};

/* snow cover: grows on surfaces (window tops, the bottom edge, snow below),
 * falls away when what held it moves */
static const char *PILE_STEP = FS_HEAD
    "uniform sampler2D uS;uniform vec4 uWin[12];uniform int uNWin;uniform float uRate,uMelt,uT;\n"
    "bool wtop(vec2 c){vec2 u=c/uRes;u.y=1.-u.y;float py=1./uRes.y;"
    "for(int i=0;i<12;i++){if(i>=uNWin)break;vec4 w=uWin[i];if(u.x>w.x+.004&&u.x<w.x+w.z-.004&&abs(u.y-w.y)<py*1.5)return true;}return false;}\n"
    "void main(){vec2 c=gl_FragCoord.xy;vec2 t=1./uRes;vec2 uv=c*t;float s=texture(uS,uv).r;\n"
    " float below=c.y<1.?1.:texture(uS,uv-vec2(0.,t.y)).r;\n"
    " bool surf=c.y<1.||wtop(c-vec2(0.,1.));\n"
    /* drifts: how deep the snow may get here */
    " float cap=2.+20.*pow(vnoise(vec2(c.x*.02,3.1)),1.5)+5.*vnoise(vec2(c.x*.13,7.));\n"
    " float depth=0.;for(int i=1;i<=28;i++){if(float(i)>cap)break;depth+=step(.7,texture(uS,uv-vec2(0.,t.y*float(i))).r);if(c.y-float(i)<0.)break;}\n"
    " float bl=c.y<1.?1.:texture(uS,uv-t).r,br=c.y<1.?1.:texture(uS,uv+vec2(t.x,-t.y)).r;\n"
    " bool hold=surf||below>.7;bool sup=surf||(below>.7&&bl>.7&&br>.7);\n"
    " if(sup&&depth+1.<cap)s+=uRate*h21(c+fract(uT)*91.)*(1.-s*.5);\n"
    " else if(!hold)s-=.12;\n"
    " s-=uMelt;\n"
    " o=vec4(clamp(s,0.,1.),0.,0.,1.);}\n";

static const char *SNOW_FS = FS_HEAD
    "uniform sampler2D uPile;uniform float uT,uAmt,uWind,uPiles;\n"
    "float flake(vec2 p,float sc,float sp,float seed){p*=sc;p.y+=uT*sp*sc;p.x+=uT*uWind*sp*sc*.8+sin(p.y*.35+seed)*.6;\n"
    " vec2 i=floor(p),f=fract(p);float h=h21(i+seed);if(h>uAmt*.9+.05)return 0.;\n"
    " vec2 c=vec2(.2+.6*h21(i+seed+1.3),.2+.6*h21(i+seed+2.7));float r=length(f-c);float sz=.06+.09*h21(i+seed+5.1);\n"
    " return smoothstep(sz,sz*.3,r);}\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 p=gl_FragCoord.xy/uRes.y;p.y=-p.y;\n"
    " float a=flake(p,9.,.06,1.)*.5+flake(p,15.,.05,7.)*.7+flake(p,26.,.035,13.)*.9+flake(p,44.,.025,19.)*.6;\n"
    " vec3 c=vec3(.95,.97,1.);\n"
    " float s=uPiles>.5?texture(uPile,uv).r:0.;float m=smoothstep(.35,.65,s);\n"
    " vec2 t=1./vec2(textureSize(uPile,0));float top=m*(1.-smoothstep(.35,.65,texture(uPile,uv+vec2(0.,t.y*1.5)).r));\n"
    " vec3 pc=mix(vec3(.78,.84,.95),vec3(1.),.6+.4*h21(floor(gl_FragCoord.xy*.5)))+top*.15;\n"
    " vec3 col=mix(c,pc,m);float al=max(clamp(a,0.,1.)*.9,m*.97);\n"
    " o=vec4(col*al,al);}\n";

static const char *RAIN_FS = FS_HEAD
    "uniform sampler2D uScene;uniform float uT,uAmt,uWind,uFlash;\n"
    "float streaks(vec2 p,float sc,float sp,float seed){p.x+=p.y*uWind*.35;p*=vec2(sc,sc*.06);p.y+=uT*sp;\n"
    " vec2 i=floor(p),f=fract(p);float h=h21(vec2(i.x,i.y)+seed);if(h>uAmt*.6+.05)return 0.;\n"
    " float x=.5+.35*(h21(vec2(i.x,i.y)+seed+3.)-.5);return smoothstep(.06,0.,abs(f.x-x))*smoothstep(0.,.3,f.y)*smoothstep(1.,.6,f.y);}\n"
    /* drops on the glass: each cell has one, it grows, then slides */
    "vec3 drop(vec2 p,float sc,float seed){p*=sc;vec2 i=floor(p);float h=h21(i+seed);\n"
    " float life=fract(uT*(.05+.1*h)+h*7.);float slide=smoothstep(.75,1.,life);\n"
    " vec2 c=vec2(.25+.5*h21(i+seed+1.),.8-slide*1.4);vec2 d=fract(p)-c;d.y*=1.+slide*1.5;\n"
    " float r=(.08+.14*h21(i+seed+4.))*smoothstep(0.,.3,life);if(h>uAmt*.7+.1||r<.005)return vec3(0.);\n"
    " float l=length(d);return vec3(d/max(r,1e-3),smoothstep(r,r*.75,l));}\n"
    "void main(){vec2 uv=gl_FragCoord.xy/uRes;vec2 p=gl_FragCoord.xy/uRes.y;\n"
    " vec3 d1=drop(p,7.,3.),d2=drop(p,13.,9.);vec3 d=d1.z>d2.z?d1:d2;\n"
    " vec3 col=vec3(0.);float al=0.;\n"
    " if(d.z>0.){vec3 bg=texture(uScene,uv-d.xy*.03).rgb;float hl=pow(max(0.,1.-length(d.xy-vec2(-.35,.35))),8.);"
    "  col=bg*1.08+hl*.6;al=d.z;}\n"
    " float s=streaks(p,60.,9.,1.)*.25+streaks(p,110.,13.,5.)*.18;\n"
    " col=col*al+vec3(.8,.85,.95)*s*(1.-al);al=max(al,s);\n"
    " col+=vec3(.85,.9,1.)*uFlash;al=max(al,uFlash);\n"
    " o=vec4(col,al);}\n";

Overlay *overlay_create(void) {
    Overlay *o = calloc(1, sizeof *o);
    o->p_pile = prog(PILE_STEP);
    o->p_snow = prog(SNOW_FS);
    o->p_rain = prog(RAIN_FS);
    if (!o->p_pile || !o->p_snow || !o->p_rain) { overlay_destroy(o); return NULL; }
    return o;
}

void overlay_destroy(Overlay *o) {
    if (!o) return;
    if (o->pile.tex[0]) pair_free(&o->pile);
    GLuint progs[] = {o->p_pile, o->p_snow, o->p_rain};
    for (int i = 0; i < 3; i++) if (progs[i]) glDeleteProgram(progs[i]);
    free(o);
}

void overlay_draw(Overlay *o, Gfx *g, const FrameIn *in, const Weather *w, bool piles, float dt) {
    o->t += dt;
    /* fade the weather in and out instead of switching it */
    float target = w->kind == WX_NONE ? 0 : w->amount;
    o->level += (target - o->level) * (1 - expf(-dt * 0.3f));
    bool snow = w->kind == WX_SNOW;
    int qw = g->w / 2, qh = g->h / 2;
    if (o->pile.tex[0] && (o->pw != qw || o->ph != qh)) { pair_free(&o->pile); memset(&o->pile, 0, sizeof o->pile); }
    if (!o->pile.tex[0]) {
        pair_make(&o->pile, qw, qh, NULL);
        o->pw = qw;
        o->ph = qh;
    }
    glBindVertexArray(g->vao);
    /* the cover keeps updating (and melting) even after the snow stops */
    if (piles) {
        pw(&o->pile);
        glUseProgram(o->p_pile);
        U2(o->p_pile, "uRes", (float)qw, (float)qh);
        bindt(o->p_pile, "uS", 0, pr(&o->pile));
        glUniform4fv(glGetUniformLocation(o->p_pile, "uWin"), 12, &in->win[0][0]);
        UI(o->p_pile, "uNWin", in->nwin);
        U1(o->p_pile, "uRate", snow ? 0.07f * o->level : 0);
        U1(o->p_pile, "uMelt", snow ? 0.0f : 0.004f);
        U1(o->p_pile, "uT", o->t);
        draw();
        pswap(&o->pile);
    }
    if (w->kind == WX_STORM) {
        if (rf(&(R){(uint64_t)(o->t * 1000)}) < dt * 0.08f) o->bolt = 1;
        o->flash = o->bolt * (0.5f + 0.5f * sinf(o->t * 60));
        o->bolt *= expf(-dt * 5);
    } else {
        o->flash = 0;
    }
    if (o->level < 0.01f && !piles) return;

    glBindFramebuffer(GL_FRAMEBUFFER, g->surf == EGL_NO_SURFACE ? g->fbo_screen : 0);
    glViewport(0, 0, g->w, g->h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (snow || (piles && w->kind == WX_NONE)) {
        glUseProgram(o->p_snow);
        U2(o->p_snow, "uRes", (float)g->w, (float)g->h);
        bindt(o->p_snow, "uPile", 0, pr(&o->pile));
        U1(o->p_snow, "uT", o->t);
        U1(o->p_snow, "uAmt", snow ? o->level : 0);
        U1(o->p_snow, "uWind", w->wind);
        U1(o->p_snow, "uPiles", piles ? 1.0f : 0.0f);
        draw();
    } else if (w->kind == WX_RAIN || w->kind == WX_STORM) {
        glUseProgram(o->p_rain);
        U2(o->p_rain, "uRes", (float)g->w, (float)g->h);
        bindt(o->p_rain, "uScene", 0, g->tex_out[g->cur]);
        U1(o->p_rain, "uT", o->t);
        U1(o->p_rain, "uAmt", o->level);
        U1(o->p_rain, "uWind", w->wind);
        U1(o->p_rain, "uFlash", o->flash * 0.6f);
        draw();
    }
    glDisable(GL_BLEND);
}
