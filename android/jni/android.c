/*
 * mira on Android: a live wallpaper.
 *
 * The scene generator, the simulations and the weather are mira's own
 * (jni/mira, barely touched). This file is what main.c, wl.c and fwm.c are on
 * the desktop: the engine loop (scene rotation, crossfades, the sixteen
 * drifting parameters, taste and favourites), an EGL window from Android's
 * Surface, and the finger in place of fwm's windows and the pointer.
 *
 * Each wallpaper surface (home screen, preview) gets its own render thread
 * and GL context. Settings, the wallpaper image and commands are shared.
 */
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "fwm.h"
#include "gen.h"
#include "gfx.h"
#include "sim.h"
#include "weather.h"
#include "visitor.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "mira", __VA_ARGS__)

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* one random stream per render thread, as main.c has one per process */
static _Thread_local uint64_t rng_s;
static uint64_t rnd64(void) {
    uint64_t z = (rng_s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static float rndf(void) { return (float)(rnd64() >> 40) / 16777216.0f; }

/* ---------- shared state (settings activity <-> render threads) ---------- */

static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER;
static Config g_cfg;
static int g_cfg_ver;
static uint8_t *g_wall;           /* RGBA, top row first */
static int g_wall_w, g_wall_h, g_wall_ver;
static float g_pal[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
static char g_dir[512] = ".";
static int g_cmd[8];              /* counters: next, fav, prev, show, shake, mutate, random, visit */
static int g_mut;                 /* which gene the last mutate changes */
static uint64_t g_show;           /* seed for "show" */
static char g_now[320];
static uint64_t g_last_seed;      /* survives a surface being recreated */
static bool g_inited;

static void state_path(char *out, size_t n, const char *file) { snprintf(out, n, "%s/%s", g_dir, file); }

static void phone_defaults(Config *c) {
    config_defaults(c);
    /* a phone, not a second monitor: cheaper, and the finger is the pointer */
    c->fps = 30;
    c->scale = 0.5f;
    c->idle = 20;
    c->duration = 90;
    c->busy_duration = 180;
    c->transition = 6;
    c->r_cursor = 1.0f;
    c->r_window_events = 0.6f;
    c->r_desktops = 0;
    c->audio = false;        /* until switched on in the settings: it needs a permission */
    c->music = false;
    c->ambient = false;
    c->physarum_agents = 160000;
    c->fluid_res = 192;
    c->rd_steps = 8;
    c->weather_online = false;
    c->guard_min_scale = 0.25f;
}

/* ---------- sound ----------
 * audio.c's analysis: a 1024-point FFT, three bands and a level, each divided
 * by its own slowly falling peak, and a beat when the bass jumps. The samples
 * come from Java: the Visualizer (what the phone plays, a 1024-sample snapshot
 * ~20 times a second) or the microphone (a continuous stream). The time
 * constants are in seconds, so both rates behave alike. */

#define AN 1024

typedef struct {
    float bass, mid, treble, level;
    float beat;
    int beats;
} AudioState;

static pthread_mutex_t A = PTHREAD_MUTEX_INITIALIZER;
static AudioState g_au;
static float a_ring[AN];
static float a_peak[4] = {1e-4f, 1e-4f, 1e-4f, 1e-4f}, a_sm[4], a_bass_avg, a_beat, a_last_bass, a_cool;
static double a_last;
static float a_gain = 1;

static void fft(float *re, float *im, int n) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float a = -2 * (float)M_PI / len;
        float wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                float ur = re[i + k], ui = im[i + k];
                float vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
                float vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
                re[i + k] = ur + vr; im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
                float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}

static float band(const float *mag, float rate, float f0, float f1) {
    int a = (int)(f0 * AN / rate), b = (int)(f1 * AN / rate);
    if (a < 1) a = 1;
    if (b > AN / 2) b = AN / 2;
    float s = 0;
    for (int i = a; i < b; i++) s += mag[i];
    return b > a ? s / (b - a) : 0;
}

/* n new samples at `rate` Hz; `floor` is the level below which it is silence */
static void audio_feed(const float *x, int n, float rate, float floor_) {
    if (n <= 0 || rate <= 0) return;
    pthread_mutex_lock(&A);
    double now = mono();
    float dt = a_last > 0 ? (float)(now - a_last) : 0.01f;
    if (dt > 0.5f) dt = 0.5f;
    if (dt < 1e-3f) dt = 1e-3f;
    a_last = now;
    if (n >= AN) memcpy(a_ring, x + n - AN, sizeof a_ring);
    else {
        memmove(a_ring, a_ring + n, (AN - n) * sizeof(float));
        memcpy(a_ring + AN - n, x, n * sizeof(float));
    }
    static float re[AN], im[AN], mag[AN / 2 + 1];
    for (int i = 0; i < AN; i++) {
        re[i] = a_ring[i] * (0.5f - 0.5f * cosf(2 * (float)M_PI * i / (AN - 1)));
        im[i] = 0;
    }
    fft(re, im, AN);
    for (int i = 0; i <= AN / 2; i++) mag[i] = sqrtf(re[i] * re[i] + im[i] * im[i]);
    float v[4];
    v[0] = band(mag, rate, 30, 160);
    v[1] = band(mag, rate, 160, 2000);
    v[2] = band(mag, rate, 2000, 12000);
    int m = n < AN ? n : AN;
    float rms = 0;
    for (int i = AN - m; i < AN; i++) rms += a_ring[i] * a_ring[i];
    v[3] = sqrtf(rms / m);
    /* audio.c runs ~94 analyses a second; its per-step constants, per second */
    float steps = dt * 94;
    float fall = powf(0.9995f, steps);
    bool quiet = v[3] < floor_;
    for (int k = 0; k < 4; k++) {
        a_peak[k] = fmaxf(a_peak[k] * fall, v[k]);
        if (a_peak[k] < 1e-4f) a_peak[k] = 1e-4f;
        float xk = fminf(v[k] / a_peak[k] * a_gain, 1.5f);
        if (quiet) xk = 0;
        float a = xk > a_sm[k] ? 1 - powf(0.5f, steps) : 1 - powf(0.88f, steps);
        a_sm[k] += (xk - a_sm[k]) * a;
    }
    a_bass_avg += (a_sm[0] - a_bass_avg) * (1 - powf(0.95f, steps));
    if (a_cool > 0) a_cool -= dt;
    if (a_sm[0] > a_bass_avg * 1.35f + 0.08f && a_sm[0] > a_last_bass && a_cool <= 0 && !quiet) {
        a_beat = 1;
        g_au.beats++;
        a_cool = 0.2f;
    }
    a_last_bass = a_sm[0];
    a_beat *= powf(0.9f, steps);
    g_au.bass = a_sm[0];
    g_au.mid = a_sm[1];
    g_au.treble = a_sm[2];
    g_au.level = a_sm[3];
    g_au.beat = a_beat;
    pthread_mutex_unlock(&A);
}

/* the latest analysis; it fades to nothing when no samples come */
static AudioState audio_get(void) {
    pthread_mutex_lock(&A);
    AudioState s = g_au;
    double age = a_last > 0 ? mono() - a_last : 1e9;
    pthread_mutex_unlock(&A);
    if (age > 0.5) {
        float k = age > 3 ? 0 : expf(-(float)(age - 0.5) * 2);
        s.bass *= k; s.mid *= k; s.treble *= k; s.level *= k; s.beat *= k;
    }
    return s;
}

/* ---------- taste and favourites (files in the app's own directory) ---------- */

static void taste_load(float w[MAX_KINDS]) {
    for (int i = 0; i < MAX_KINDS; i++) w[i] = 1;
    char path[600];
    state_path(path, sizeof path, "taste");
    FILE *f = fopen(path, "r");
    if (!f) return;
    char name[64];
    float v;
    while (fscanf(f, "%63s %f", name, &v) == 2)
        for (int k = 0; k < gen_kind_count(); k++)
            if (!strcmp(gen_kind_name(k), name)) w[k] = v;
    fclose(f);
}

static void taste_save(const float w[MAX_KINDS]) {
    char path[600];
    state_path(path, sizeof path, "taste");
    pthread_mutex_lock(&G);
    FILE *f = fopen(path, "w");
    if (f) {
        for (int k = 0; k < gen_kind_count(); k++) fprintf(f, "%s %.3f\n", gen_kind_name(k), w[k]);
        fclose(f);
    }
    pthread_mutex_unlock(&G);
}

static int load_favorites(uint64_t *seeds, int max) {
    char path[600];
    state_path(path, sizeof path, "favorites");
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    char line[512];
    while (n < max && fgets(line, sizeof line, f)) {
        uint64_t s = strtoull(line, NULL, 0);
        if (s) seeds[n++] = s;
    }
    fclose(f);
    return n;
}

/* ---------- the engine (main.c's, without fwm, audio and the other monitor) ---------- */

typedef struct {
    Config cfg;
    int cfg_ver;
    Gfx g;
    Fwm f;                 /* only energy, palette, last_event and the finger's track */
    double t, clock;
    float P[16], PT[16];
    double next_wander;
    uint64_t seed[2];
    char desc[2][256];
    Sim *sim[2];
    bool trans;
    float mix;
    int style;
    double last_switch;
    int wall_ver;
    float taste[MAX_KINDS];
    float flash;
    AudioState au;
    int beats_seen;
    float mouse[4];
    float bright, speedmul;
    Overlay *ov;
    Visitor *vis;
    bool visit_now;
    Weather wx;
    uint64_t hist[64];
    int nhist;
} Engine;

static uint8_t *wall_fallback(const float pal[4][3], int w, int h) {
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px) return NULL;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float u = (float)x / w, v = (float)y / h;
            float g = v * v;
            float dx = u - 0.65f, dy = v - 0.35f;
            float glow = expf(-(dx * dx + dy * dy) * 9.0f);
            uint8_t *p = px + ((size_t)y * w + x) * 4;
            for (int c = 0; c < 3; c++) {
                float val = pal[1][c] * (1 - g) + pal[0][c] * g + pal[2][c] * glow * 0.8f;
                val *= 0.85f + 0.15f * sinf((u * 7 + v * 3) * 6.2831853f);
                p[c] = (uint8_t)(fminf(fmaxf(val, 0), 1) * 255);
            }
            p[3] = 255;
        }
    }
    return px;
}

static void wall_sync(Engine *e, bool force) {
    pthread_mutex_lock(&G);
    if (!force && e->wall_ver == g_wall_ver) { pthread_mutex_unlock(&G); return; }
    e->wall_ver = g_wall_ver;
    memcpy(e->f.tpal, g_pal, sizeof g_pal);
    if (g_wall) {
        gfx_set_wall(&e->g, g_wall, g_wall_w, g_wall_h);
        pthread_mutex_unlock(&G);
        return;
    }
    pthread_mutex_unlock(&G);
    int w = e->g.rw, h = e->g.rh;
    if (w > 1024) { h = h * 1024 / w; w = 1024; }
    uint8_t *px = wall_fallback(e->f.tpal, w, h);
    if (px) gfx_set_wall(&e->g, px, w, h);
    free(px);
}

static int load_scene(Engine *e, int slot, uint64_t seed) {
    for (int tries = 0; tries < 8; tries++) {
        int kind = gen_seed_kind(seed);
        if (gen_is_sim(kind)) {
            Sim *s = sim_create(&e->g, gen_sim_index(kind), seed, &e->cfg, e->desc[slot], sizeof e->desc[slot]);
            if (s) {
                gfx_unload(&e->g, slot);
                sim_destroy(e->sim[slot]);
                e->sim[slot] = s;
                e->seed[slot] = seed;
                return 0;
            }
            LOG("%s cannot run here, picking another scene", gen_kind_name(kind));
        } else {
            char err[4096];
            SceneInfo info;
            char *src = gen_scene(seed, &info);
            if (src && gfx_load(&e->g, slot, src, err, sizeof err) == 0) {
                free(src);
                sim_destroy(e->sim[slot]);
                e->sim[slot] = NULL;
                e->seed[slot] = seed;
                snprintf(e->desc[slot], sizeof e->desc[slot], "%s", info.desc);
                return 0;
            }
            LOG("scene 0x%016llx failed to compile (%s): %s", (unsigned long long)seed, info.desc, err);
            free(src);
        }
        seed = gen_seed((kind + 1) % gen_kind_count(), rnd64());
    }
    return -1;
}

static void finish_transition(Engine *e) {
    if (!e->trans) return;
    gfx_promote(&e->g);
    sim_destroy(e->sim[0]);
    e->sim[0] = e->sim[1];
    e->sim[1] = NULL;
    e->seed[0] = e->seed[1];
    memcpy(e->desc[0], e->desc[1], sizeof e->desc[0]);
    e->trans = false;
    e->mix = 0;
}

static void start_transition(Engine *e, uint64_t seed, double now) {
    finish_transition(e);
    if (e->seed[0] && (!e->nhist || e->hist[e->nhist - 1] != e->seed[0])) {
        if (e->nhist == 64) { memmove(e->hist, e->hist + 1, sizeof e->hist[0] * 63); e->nhist--; }
        e->hist[e->nhist++] = e->seed[0];
    }
    if (load_scene(e, 1, seed) != 0) return;
    e->trans = true;
    e->mix = 0;
    e->style = (int)(rnd64() % 4);
    e->last_switch = now;
    for (int i = 0; i < 16; i++) e->PT[i] = rndf();
    LOG("-> 0x%016llx  %s", (unsigned long long)e->seed[1], e->desc[1]);
}

static int pick_kind(Engine *e) {
    float w[MAX_KINDS], tot = 0;
    int in_cat[GEN_CAT_COUNT] = {0};
    for (int k = 0; k < gen_kind_count(); k++) in_cat[gen_kind_cat(k)]++;
    for (int k = 0; k < gen_kind_count(); k++) {
        int cat = gen_kind_cat(k);
        float cw = cat == GEN_CAT_ABSTRACT ? e->cfg.w_abstract : cat == GEN_CAT_WALL ? e->cfg.w_wallpaper
                 : cat == GEN_CAT_SIM ? e->cfg.w_simulation : cat == GEN_CAT_SPACE ? e->cfg.w_space : e->cfg.w_labyrinth;
        if (gen_is_sim(k) && SIM_NEEDS_COMPUTE(gen_sim_index(k)) && !e->g.es31) cw = 0;
        w[k] = fmaxf(cw, 0) * fmaxf(e->cfg.family[k], 0) * (e->cfg.taste ? e->taste[k] : 1) / in_cat[cat];
        tot += w[k];
    }
    if (tot <= 0) return 0;
    float x = rndf() * tot;
    for (int k = 0; k < gen_kind_count(); k++) { if (x < w[k]) return k; x -= w[k]; }
    return gen_kind_count() - 1;
}

static uint64_t next_seed(Engine *e) {
    uint64_t favs[256];
    int nf = load_favorites(favs, 256);
    if (nf >= 2 && e->cfg.taste && rndf() < e->cfg.taste_breed) {
        uint64_t a = favs[rnd64() % nf], b = favs[rnd64() % nf];
        return gen_breed(a, b, rnd64());
    }
    if (nf >= 1 && rndf() < e->cfg.favorites) {
        uint64_t s = favs[rnd64() % nf];
        if (s != e->seed[0]) return s;
    }
    return gen_seed(pick_kind(e), rnd64());
}

static void like(Engine *e, uint64_t seed) {
    int k = gen_seed_kind(seed);
    e->taste[k] = fminf(e->taste[k] * (1 + 0.3f * e->cfg.taste_learn), 4.0f);
    taste_save(e->taste);
}

static void skip(Engine *e, uint64_t seed) {
    int k = gen_seed_kind(seed);
    e->taste[k] = fmaxf(e->taste[k] * (1 - 0.12f * e->cfg.taste_learn), 0.2f);
    taste_save(e->taste);
}

static float night_factor(const Config *c) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    float h = tm.tm_hour + tm.tm_min / 60.0f;
    float len = fmodf(c->night_end - c->night_start + 48, 24);
    if (len <= 0) return 0;
    float into = fmodf(h - c->night_start + 48, 24);
    if (into <= len) return fminf(fminf(into + 0.5f, len - into + 0.5f), 1.0f);
    return 0;
}

static float frame_energy(Engine *e) {
    return e->f.energy * e->cfg.r_window_events + e->au.level * e->cfg.r_audio_energy * 0.6f;
}

/* the finger: fwm's window tracks, smoothed the same way */
static void touch_update(Engine *e, float dt) {
    Fwm *f = &e->f;
    float k = 1 - expf(-dt * 5);
    for (int i = 0; i < f->ntr; i++) {
        Track *t = &f->tr[i];
        t->x += (t->tx - t->x) * k; t->y += (t->ty - t->y) * k;
        t->w += (t->tw - t->w) * k; t->h += (t->th - t->h) * k;
        float target = t->alive ? 1.0f : 0.0f;
        float rate = t->alive ? 3.0f : 0.8f;
        t->strength += (target - t->strength) * (1 - expf(-dt * rate));
        t->focus += (t->tfocus - t->focus) * (1 - expf(-dt * 3));
        t->pulse *= expf(-dt * 1.2f);
    }
    for (int i = 0; i < f->ntr;) {
        if (!f->tr[i].alive && f->tr[i].strength < 0.01f) f->tr[i] = f->tr[--f->ntr];
        else i++;
    }
    f->energy *= expf(-dt * 0.45f);
    if (f->energy > 2.0f) f->energy = 2.0f;
    float pk = 1 - expf(-dt * 0.8f);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) f->pal[i][j] += (f->tpal[i][j] - f->pal[i][j]) * pk;
}

static int touch_pack(Fwm *f, float win[MAX_WIN][4], float wini[MAX_WIN][4]) {
    int n = f->ntr < MAX_WIN ? f->ntr : MAX_WIN;
    for (int i = 0; i < n; i++) {
        Track *t = &f->tr[i];
        win[i][0] = t->x; win[i][1] = t->y; win[i][2] = t->w; win[i][3] = t->h;
        wini[i][0] = t->strength; wini[i][1] = t->focus; wini[i][2] = t->hue; wini[i][3] = t->pulse;
    }
    return n;
}

static void engine_step(Engine *e, double now, float dt) {
    Fwm *f = &e->f;
    Config *c = &e->cfg;
    touch_update(e, dt);
    if (f->kick) {
        int n = (int)(3 * c->r_window_events + 0.5f);
        for (int i = 0; i < n; i++) e->PT[rnd64() & 15] = rndf();
        f->kick = false;
    }
    if (now >= e->next_wander) {
        for (int i = 0; i < 2; i++) {
            int k = (int)(rnd64() & 15);
            float v = e->PT[k] + (rndf() - 0.5f) * 0.6f;
            e->PT[k] = v < 0 ? -v : (v > 1 ? 2 - v : v);
        }
        e->next_wander = now + 3 + rndf() * 5;
    }
    if (c->audio) e->au = audio_get();
    else memset(&e->au, 0, sizeof e->au);
    if (e->au.beats != e->beats_seen) {
        e->beats_seen = e->au.beats;
        e->flash = 1;
        f->energy += 0.25f * c->r_beat;
    }
    e->flash *= expf(-dt * 6);

    float energy = frame_energy(e);
    float pr = 1 - expf(-dt * (0.12f + energy * 0.5f));
    for (int i = 0; i < 16; i++) e->P[i] += (e->PT[i] - e->P[i]) * pr;

    float nf = c->time ? night_factor(c) : 0;
    e->bright = 1 + (c->night_brightness - 1) * nf;
    e->speedmul = 1 + (c->night_speed - 1) * nf;
    e->t += dt * c->speed * e->speedmul * (1 + energy * 1.2f);
    e->clock += dt;
    e->mouse[2] *= expf(-dt * 3);

    float dur = now - f->last_event > c->idle ? c->duration : c->busy_duration;
    if (!e->trans && dur > 0 && now - e->last_switch > dur) start_transition(e, next_seed(e), now);
    if (e->trans) {
        e->mix += dt / fmaxf(c->transition, 0.1f);
        if (e->mix >= 1) finish_transition(e);
    }
}

static void engine_frame(Engine *e, float dt) {
    Config *c = &e->cfg;
    FrameIn in;
    memset(&in, 0, sizeof in);
    in.t = (float)fmod(e->t, 3600.0);
    in.energy = frame_energy(e);
    in.mix = e->mix;
    in.clock = (float)fmod(e->clock, 1000.0);
    in.style = e->style;
    memcpy(in.P, e->P, sizeof in.P);
    in.nwin = touch_pack(&e->f, in.win, in.wini);
    for (int i = 0; i < in.nwin; i++) in.wini[i][1] *= c->r_focus;
    static const float neutral[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
    float th = fminf(fmaxf(c->r_theme, 0), 1);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) in.pal[i][j] = neutral[i][j] + (e->f.pal[i][j] - neutral[i][j]) * th;
    in.opacity = 1;
    memcpy(in.mouse, e->mouse, sizeof in.mouse);
    in.react[0] = c->r_audio_bass;
    in.react[1] = c->r_audio_treble;
    in.react[2] = c->r_cursor;
    in.react[3] = c->r_windows;
    in.side = e->f.side;
    in.bright = e->bright;
    in.audio[0] = e->au.bass;
    in.audio[1] = e->au.mid;
    in.audio[2] = e->au.treble;
    in.audio[3] = e->au.level;
    in.beat = e->au.beat * c->r_beat;
    in.spark = e->au.treble * c->r_audio_treble;
    in.flash = e->flash * c->r_beat;
    for (int i = 0; i < 3; i++) in.ambcol[i] = 0.5f;
    int n = e->trans ? 2 : 1;
    for (int s = 0; s < n; s++) {
        if (e->sim[s]) sim_frame(e->sim[s], &e->g, s, &in, dt);
        else gfx_draw_scene(&e->g, s, &in);
    }
    gfx_finish(&e->g, &in, e->trans);
    /* paper visitors from the labyrinth, never over a labyrinth scene itself */
    if (!e->vis) e->vis = visitor_create();
    if (e->vis) {
        if (e->visit_now) { visitor_start(e->vis, (float)e->g.w / e->g.h); e->visit_now = false; }
        bool lab = gen_kind_cat(gen_seed_kind(e->seed[0])) == GEN_CAT_LAB ||
                   (e->trans && gen_kind_cat(gen_seed_kind(e->seed[1])) == GEN_CAT_LAB);
        visitor_draw(e->vis, &e->g, &in, c->visitors, !lab, dt);
    }
    if (e->wx.kind != WX_NONE || (e->ov && c->weather_piles)) {
        if (!e->ov) e->ov = overlay_create();
        if (e->ov) overlay_draw(e->ov, &e->g, &in, &e->wx, c->weather_piles, dt);
    }
}

static void engine_seed(Engine *e, uint64_t seed) {
    rng_s = seed ^ 0xA5A5A5A5DEADBEEFULL;
    for (int i = 0; i < 16; i++) e->P[i] = e->PT[i] = rndf();
    e->bright = e->speedmul = 1;
}

/* ---------- one wallpaper surface ---------- */

typedef struct {
    ANativeWindow *win;
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool quit, visible, resized;
    /* the finger, written by the UI thread */
    bool down;
    float fx, fy;          /* pixels */
    int taps;              /* touch-downs */
    int doubles;           /* double taps */
    int ww, wh;
} Inst;

static void apply_shared(Engine *e, int cmd_seen[8], double now) {
    pthread_mutex_lock(&G);
    if (e->cfg_ver != g_cfg_ver) {
        e->cfg = g_cfg;
        e->cfg_ver = g_cfg_ver;
    }
    int cmd[8];
    memcpy(cmd, g_cmd, sizeof cmd);
    uint64_t show = g_show;
    int mut = g_mut;
    pthread_mutex_unlock(&G);
    if (cmd[6] != cmd_seen[6]) {   /* random: any kind that is switched on, all equally likely, a fresh seed */
        cmd_seen[6] = cmd[6];
        int ok[MAX_KINDS], n = 0;
        for (int k = 0; k < gen_kind_count(); k++) {
            if (e->cfg.family[k] <= 0) continue;
            if (gen_is_sim(k) && SIM_NEEDS_COMPUTE(gen_sim_index(k)) && !e->g.es31) continue;
            ok[n++] = k;
        }
        if (n == 0)
            for (int k = 0; k < gen_kind_count(); k++) ok[n++] = k;
        /* something else than what is on screen, when there is a choice */
        int cur = gen_seed_kind(e->seed[e->trans ? 1 : 0]);
        int k = ok[rnd64() % n];
        for (int tries = 0; k == cur && n > 1 && tries < 16; tries++) k = ok[rnd64() % n];
        start_transition(e, gen_seed(k, rnd64()), now);
    }
    if (cmd[7] != cmd_seen[7]) {   /* a paper visitor now */
        cmd_seen[7] = cmd[7];
        e->visit_now = true;
    }
    if (cmd[4] != cmd_seen[4]) {   /* shake the numbers: new targets for all sixteen, and haste */
        cmd_seen[4] = cmd[4];
        for (int i = 0; i < 16; i++) e->PT[i] = rndf();
        e->f.energy += 1.5f;
        e->f.last_event = now;
    }
    if (cmd[5] != cmd_seen[5]) {   /* mutate one gene of what is on screen */
        cmd_seen[5] = cmd[5];
        static const uint64_t gene[5] = {0x03FF000000000000ULL, 0x0000FFFF00000000ULL, 0x00000000FFFF0000ULL,
                                         0x000000000000FFFFULL, 0x03FFFFFFFFFFFFFFULL};
        uint64_t m = gene[mut < 0 || mut > 4 ? 0 : mut];
        uint64_t cur = e->seed[e->trans ? 1 : 0];
        uint64_t ns = (cur & ~m) | (rnd64() & m);
        if (ns == cur) ns ^= m & (m >> 1);
        e->f.last_event = now;
        start_transition(e, ns, now);
    }
    if (cmd[2] != cmd_seen[2]) {   /* prev */
        cmd_seen[2] = cmd[2];
        finish_transition(e);
        if (e->nhist) {
            uint64_t p = e->hist[--e->nhist];
            start_transition(e, p, now);
            e->nhist--;
            if (e->nhist < 0) e->nhist = 0;
        }
    }
    if (cmd[0] != cmd_seen[0]) {   /* next */
        cmd_seen[0] = cmd[0];
        if (e->cfg.taste && now - e->last_switch > 3 && now - e->last_switch < 30) skip(e, e->seed[e->trans ? 1 : 0]);
        start_transition(e, next_seed(e), now);
    }
    if (cmd[3] != cmd_seen[3]) {   /* show a seed */
        cmd_seen[3] = cmd[3];
        start_transition(e, show, now);
    }
    if (cmd[1] != cmd_seen[1]) {   /* favourite */
        cmd_seen[1] = cmd[1];
        int sl = e->trans ? 1 : 0;
        char path[600];
        state_path(path, sizeof path, "favorites");
        pthread_mutex_lock(&G);
        FILE *ff = fopen(path, "a");
        if (ff) { fprintf(ff, "0x%016llx  %s\n", (unsigned long long)e->seed[sl], e->desc[sl]); fclose(ff); }
        pthread_mutex_unlock(&G);
        if (e->cfg.taste) like(e, e->seed[sl]);
    }
}

static void *render_main(void *arg) {
    Inst *I = arg;
    Engine *e = calloc(1, sizeof *e);
    pthread_mutex_lock(&G);
    e->cfg = g_cfg;
    e->cfg_ver = g_cfg_ver;
    int cmd_seen[8];
    memcpy(cmd_seen, g_cmd, sizeof cmd_seen);
    uint64_t resume = g_last_seed;
    pthread_mutex_unlock(&G);

    if (gfx_init_wayland(&e->g, NULL, (struct wl_egl_window *)I->win, false) != 0) {
        LOG("no GLES 3 here");
        free(e);
        return NULL;
    }
    int w = ANativeWindow_getWidth(I->win), h = ANativeWindow_getHeight(I->win);
    float scale = e->cfg.scale;
    gfx_resize(&e->g, w, h, scale);
    double now = mono();
    memset(&e->f, 0, sizeof e->f);
    e->f.side = -1;
    e->f.last_event = now;
    memcpy(e->f.pal, g_pal, sizeof g_pal);
    memcpy(e->f.tpal, g_pal, sizeof g_pal);
    taste_load(e->taste);
    wall_sync(e, true);
    engine_seed(e, ((uint64_t)time(NULL) * 2654435761ULL) ^ ((uint64_t)(uintptr_t)I << 16));
    if (load_scene(e, 0, resume ? resume : (e->cfg.seed ? e->cfg.seed : next_seed(e))) != 0) {
        LOG("no scene would load");
    }
    e->last_switch = now;
    LOG("%dx%d, render %dx%d, %s, scene %s", w, h, e->g.rw, e->g.rh, e->g.es31 ? "GLES 3.1" : "GLES 3.0", e->desc[0]);

    double last = now, next_frame = now, next_wx = now;
    int taps_seen = 0, doubles_seen = 0;
    uint64_t shown = 0;
    /* lag guard: frame times, CPU side (eglSwapBuffers blocks when the GPU falls behind) */
    double gsum = 0, gnext = now + 2, calm = now;
    int gn = 0;
    float gscale = scale;
    bool was_down = false;

    for (;;) {
        pthread_mutex_lock(&I->mu);
        bool waited = false;
        while (!I->quit && !I->visible) {
            waited = true;
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 1;
            pthread_cond_timedwait(&I->cv, &I->mu, &ts);
        }
        bool quit = I->quit, resized = I->resized, down = I->down;
        float fx = I->fx, fy = I->fy;
        int taps = I->taps, doubles = I->doubles;
        I->resized = false;
        pthread_mutex_unlock(&I->mu);
        if (quit) break;
        now = mono();
        if (now - last > 0.5) { last = now - 1.0 / 30; next_frame = now; }   /* back from hiding */
        if (waited) {
            /* while this one was hidden another (the preview in the settings) went on: carry on
               from the scene it left, and do not replay the commands it already carried out */
            pthread_mutex_lock(&G);
            memcpy(cmd_seen, g_cmd, sizeof g_cmd);
            uint64_t ls = g_last_seed;
            pthread_mutex_unlock(&G);
            if (ls && ls != e->seed[e->trans ? 1 : 0]) start_transition(e, ls, now);
        }

        apply_shared(e, cmd_seen, now);
        if (e->cfg.scale != scale) { scale = gscale = e->cfg.scale; resized = true; }
        if (resized) {
            w = ANativeWindow_getWidth(I->win);
            h = ANativeWindow_getHeight(I->win);
            EGLint sw = 0, sh = 0;
            eglQuerySurface(e->g.dpy, e->g.surf, EGL_WIDTH, &sw);
            eglQuerySurface(e->g.dpy, e->g.surf, EGL_HEIGHT, &sh);
            if (sw > 0 && sh > 0) { w = sw; h = sh; }
            gfx_resize(&e->g, w, h, gscale);
            wall_sync(e, true);
            /* a resize invalidates the targets the simulations drew into: rebuild them */
            for (int s = 0; s < 2; s++)
                if (e->sim[s]) load_scene(e, s, e->seed[s]);
        }
        wall_sync(e, false);
        if (now >= next_wx) {
            next_wx = now + 5;
            e->wx = weather_now(&e->cfg);
        }

        /* the finger: a pointer that swirls, and a window that bends, ripples and catches snow */
        {
            Fwm *f = &e->f;
            float px = (2 * fx - w) / (float)h, py = (h - 2 * fy) / (float)h;
            float target = down && e->cfg.r_cursor > 0 ? 1.0f : 0.0f;
            e->mouse[3] += (target - e->mouse[3]) * 0.15f;
            if (down) {
                e->mouse[0] += (px - e->mouse[0]) * 0.4f;
                e->mouse[1] += (py - e->mouse[1]) * 0.4f;
            }
            if (taps != taps_seen) {
                taps_seen = taps;
                e->mouse[0] = px;
                e->mouse[1] = py;
                e->mouse[2] = 1;
                f->energy += 0.5f * e->cfg.r_cursor;
                f->last_event = now;
                f->kick = true;
                /* the touch is a window under the finger */
                for (int i = 0; i < f->ntr; i++) f->tr[i].alive = false;
                if (f->ntr < 32) {
                    Track *t = &f->tr[f->ntr++];
                    memset(t, 0, sizeof *t);
                    float ww = 0.16f * h / (float)w, wh = 0.16f;
                    t->id = taps;
                    t->tw = t->w = ww;
                    t->th = t->h = wh;
                    t->tx = t->x = fx / w - ww / 2;
                    t->ty = t->y = fy / h - wh / 2;
                    t->alive = true;
                    t->tfocus = 1;
                    t->pulse = 1;
                    t->hue = rndf();
                }
            }
            if (down) {
                f->last_event = now;
                for (int i = 0; i < f->ntr; i++)
                    if (f->tr[i].alive) {
                        f->tr[i].tx = fx / w - f->tr[i].tw / 2;
                        f->tr[i].ty = fy / h - f->tr[i].th / 2;
                    }
            } else if (was_down) {
                for (int i = 0; i < f->ntr; i++) f->tr[i].alive = false;
            }
            was_down = down;
            if (doubles != doubles_seen) {
                doubles_seen = doubles;
                if (e->cfg.taste && now - e->last_switch > 3 && now - e->last_switch < 30) skip(e, e->seed[e->trans ? 1 : 0]);
                start_transition(e, next_seed(e), now);
            }
        }

        if (now >= next_frame) {
            float dt = (float)(now - last);
            if (dt > 0.1f) dt = 0.1f;
            last = now;
            engine_step(e, now, dt);
            double t0 = mono();
            engine_frame(e, dt);
            gfx_present(&e->g);
            double ft = mono() - t0;
            float fps = e->cfg.fps > 1 ? e->cfg.fps : 30;
            next_frame += 1.0 / fps;
            if (next_frame < now) next_frame = now + 0.5 / fps;

            if (e->cfg.guard && !e->trans) {
                gsum += ft;
                gn++;
                if (now >= gnext) {
                    float avg = gn ? (float)(gsum / gn) : 0;
                    gsum = 0;
                    gn = 0;
                    gnext = now + 2;
                    float budget = 1.0f / fps;
                    if (avg > budget * 1.15f && gscale > e->cfg.guard_min_scale) {
                        gscale = fmaxf(gscale * 0.8f, e->cfg.guard_min_scale);
                        calm = now;
                        gfx_resize(&e->g, w, h, gscale);
                        for (int s = 0; s < 2; s++) if (e->sim[s]) load_scene(e, s, e->seed[s]);
                        LOG("guard: %.1f ms a frame, render scale %.2f", avg * 1000, gscale);
                    } else if (avg > budget * 0.7f) {
                        calm = now;
                    } else if (gscale < scale && now - calm > 20) {
                        gscale = fminf(gscale * 1.15f, scale);
                        calm = now;
                        gfx_resize(&e->g, w, h, gscale);
                        for (int s = 0; s < 2; s++) if (e->sim[s]) load_scene(e, s, e->seed[s]);
                        LOG("guard: room again, render scale %.2f", gscale);
                    }
                }
            }

            int sl = e->trans ? 1 : 0;
            if (e->seed[sl] != shown) {
                shown = e->seed[sl];
                pthread_mutex_lock(&G);
                g_last_seed = shown;
                snprintf(g_now, sizeof g_now, "0x%016llx  %s", (unsigned long long)shown, e->desc[sl]);
                pthread_mutex_unlock(&G);
            }
        }
        double wait = next_frame - mono();
        if (wait > 0) usleep((useconds_t)(wait * 1e6));
    }

    if (e->ov) overlay_destroy(e->ov);
    visitor_destroy(e->vis);
    for (int s = 0; s < 2; s++) sim_destroy(e->sim[s]);
    gfx_unload(&e->g, 0);
    gfx_unload(&e->g, 1);
    gfx_destroy(&e->g);
    free(e);
    return NULL;
}

/* ---------- JNI ---------- */

#define JF(name) Java_io_github_iluaii_mira_Native_##name

JNIEXPORT void JNICALL JF(init)(JNIEnv *env, jclass cls, jstring dir) {
    const char *d = (*env)->GetStringUTFChars(env, dir, NULL);
    pthread_mutex_lock(&G);
    snprintf(g_dir, sizeof g_dir, "%s", d);
    if (!g_inited) {
        phone_defaults(&g_cfg);
        g_inited = true;
    }
    pthread_mutex_unlock(&G);
    (*env)->ReleaseStringUTFChars(env, dir, d);
}

JNIEXPORT jlong JNICALL JF(create)(JNIEnv *env, jclass cls, jobject surface) {
    Inst *I = calloc(1, sizeof *I);
    I->win = ANativeWindow_fromSurface(env, surface);
    if (!I->win) { free(I); return 0; }
    pthread_mutex_init(&I->mu, NULL);
    pthread_cond_init(&I->cv, NULL);
    I->visible = true;
    if (pthread_create(&I->th, NULL, render_main, I) != 0) {
        ANativeWindow_release(I->win);
        free(I);
        return 0;
    }
    return (jlong)(uintptr_t)I;
}

JNIEXPORT void JNICALL JF(resize)(JNIEnv *env, jclass cls, jlong h) {
    Inst *I = (Inst *)(uintptr_t)h;
    if (!I) return;
    pthread_mutex_lock(&I->mu);
    I->resized = true;
    pthread_cond_signal(&I->cv);
    pthread_mutex_unlock(&I->mu);
}

JNIEXPORT void JNICALL JF(visible)(JNIEnv *env, jclass cls, jlong h, jboolean v) {
    Inst *I = (Inst *)(uintptr_t)h;
    if (!I) return;
    pthread_mutex_lock(&I->mu);
    I->visible = v;
    pthread_cond_signal(&I->cv);
    pthread_mutex_unlock(&I->mu);
}

/* action: 0 down, 1 move, 2 up, 3 double tap */
JNIEXPORT void JNICALL JF(touch)(JNIEnv *env, jclass cls, jlong h, jint action, jfloat x, jfloat y) {
    Inst *I = (Inst *)(uintptr_t)h;
    if (!I) return;
    pthread_mutex_lock(&I->mu);
    I->fx = x;
    I->fy = y;
    if (action == 0) { I->down = true; I->taps++; }
    else if (action == 2) I->down = false;
    else if (action == 3) I->doubles++;
    pthread_mutex_unlock(&I->mu);
}

JNIEXPORT void JNICALL JF(destroy)(JNIEnv *env, jclass cls, jlong h) {
    Inst *I = (Inst *)(uintptr_t)h;
    if (!I) return;
    pthread_mutex_lock(&I->mu);
    I->quit = true;
    pthread_cond_signal(&I->cv);
    pthread_mutex_unlock(&I->mu);
    pthread_join(I->th, NULL);
    ANativeWindow_release(I->win);
    pthread_mutex_destroy(&I->mu);
    pthread_cond_destroy(&I->cv);
    free(I);
}

/* settings by name; kinds as "kind:NAME" */
JNIEXPORT void JNICALL JF(set)(JNIEnv *env, jclass cls, jstring jkey, jfloat v) {
    const char *k = (*env)->GetStringUTFChars(env, jkey, NULL);
    pthread_mutex_lock(&G);
    if (!g_inited) { phone_defaults(&g_cfg); g_inited = true; }
    Config *c = &g_cfg;
    if (!strcmp(k, "duration")) { c->duration = v; c->busy_duration = v * 2; }
    else if (!strcmp(k, "transition")) c->transition = v;
    else if (!strcmp(k, "scale")) c->scale = v;
    else if (!strcmp(k, "fps")) c->fps = v;
    else if (!strcmp(k, "speed")) c->speed = v;
    else if (!strcmp(k, "abstract")) c->w_abstract = v;
    else if (!strcmp(k, "wallpaper")) c->w_wallpaper = v;
    else if (!strcmp(k, "simulation")) c->w_simulation = v;
    else if (!strcmp(k, "space")) c->w_space = v;
    else if (!strcmp(k, "labyrinth")) c->w_labyrinth = v;
    else if (!strcmp(k, "visitors")) c->visitors = v;
    else if (!strcmp(k, "touch")) { c->r_cursor = v; c->r_windows = v; }
    else if (!strcmp(k, "night")) c->time = v > 0.5f;
    else if (!strcmp(k, "taste")) c->taste = v > 0.5f;
    else if (!strcmp(k, "favorites")) c->favorites = v;
    else if (!strcmp(k, "guard")) c->guard = v > 0.5f;
    else if (!strcmp(k, "sound")) c->audio = v > 0.5f;   /* 0 off, 1 what plays, 2 microphone */
    else if (!strcmp(k, "sound_react")) {
        c->r_audio_energy = v;
        c->r_audio_bass = v;
        c->r_audio_treble = v;
        c->r_beat = v;
    }
    else if (!strcmp(k, "sound_gain")) {
        pthread_mutex_lock(&A);
        a_gain = v;
        pthread_mutex_unlock(&A);
    }
    else if (!strcmp(k, "weather")) {
        static const char *m[] = {"off", "auto", "snow", "rain", "storm"};
        int i = (int)v;
        snprintf(c->weather_mode, sizeof c->weather_mode, "%s", m[i < 0 || i > 4 ? 1 : i]);
    } else if (!strcmp(k, "piles")) c->weather_piles = v > 0.5f;
    else if (!strncmp(k, "kind:", 5)) {
        for (int i = 0; i < gen_kind_count(); i++)
            if (!strcmp(gen_kind_name(i), k + 5)) c->family[i] = v;
    }
    g_cfg_ver++;
    pthread_mutex_unlock(&G);
    (*env)->ReleaseStringUTFChars(env, jkey, k);
}

/* the picture the wallpaper scenes bend: ARGB ints from a Bitmap, and its palette */
JNIEXPORT void JNICALL JF(setWall)(JNIEnv *env, jclass cls, jintArray px, jint w, jint h, jfloatArray pal) {
    uint8_t *rgba = NULL;
    if (px && w > 0 && h > 0) {
        rgba = malloc((size_t)w * h * 4);
        jint *src = (*env)->GetIntArrayElements(env, px, NULL);
        for (int i = 0; i < w * h; i++) {
            uint32_t c = (uint32_t)src[i];
            rgba[i * 4 + 0] = (c >> 16) & 255;
            rgba[i * 4 + 1] = (c >> 8) & 255;
            rgba[i * 4 + 2] = c & 255;
            rgba[i * 4 + 3] = 255;
        }
        (*env)->ReleaseIntArrayElements(env, px, src, JNI_ABORT);
    }
    float p[12];
    bool have = pal && (*env)->GetArrayLength(env, pal) >= 12;
    if (have) (*env)->GetFloatArrayRegion(env, pal, 0, 12, p);
    pthread_mutex_lock(&G);
    free(g_wall);
    g_wall = rgba;
    g_wall_w = w;
    g_wall_h = h;
    if (have) memcpy(g_pal, p, sizeof g_pal);
    else {
        static const float def[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
        memcpy(g_pal, def, sizeof g_pal);
    }
    g_wall_ver++;
    pthread_mutex_unlock(&G);
}

/* 0 next, 1 favourite, 2 previous, 4 shake the numbers, 6 a random scene, 7 a paper visitor */
JNIEXPORT void JNICALL JF(command)(JNIEnv *env, jclass cls, jint c) {
    if (c < 0 || c > 7 || c == 3 || c == 5) return;
    pthread_mutex_lock(&G);
    g_cmd[c]++;
    pthread_mutex_unlock(&G);
}

/* a new value for one gene of the current seed:
   0 shape (the formula), 1 bending, 2 colour, 3 behaviour, 4 everything but the kind */
JNIEXPORT void JNICALL JF(mutate)(JNIEnv *env, jclass cls, jint gene) {
    pthread_mutex_lock(&G);
    g_mut = gene;
    g_cmd[5]++;
    pthread_mutex_unlock(&G);
}

/* crossfade to a seed typed in ("0x..." or decimal); false if it is not a number */
JNIEXPORT jboolean JNICALL JF(showSeed)(JNIEnv *env, jclass cls, jstring js) {
    const char *t0 = (*env)->GetStringUTFChars(env, js, NULL), *t = t0;
    while (*t == ' ') t++;
    char *end = NULL;
    uint64_t s = strtoull(t, &end, 0);
    bool ok = end && end != t && s != 0;
    if (ok) {
        pthread_mutex_lock(&G);
        g_show = s;
        g_cmd[3]++;
        pthread_mutex_unlock(&G);
    }
    (*env)->ReleaseStringUTFChars(env, js, t0);
    return ok;
}

/* crossfade to a kind by name */
JNIEXPORT void JNICALL JF(show)(JNIEnv *env, jclass cls, jstring jname) {
    const char *k = (*env)->GetStringUTFChars(env, jname, NULL);
    for (int i = 0; i < gen_kind_count(); i++)
        if (!strcmp(gen_kind_name(i), k)) {
            uint64_t bits = ((uint64_t)time(NULL) * 0x9E3779B97F4A7C15ULL) ^ ((uint64_t)clock() << 20);
            bits ^= bits >> 29;
            bits *= 0xBF58476D1CE4E5B9ULL;
            pthread_mutex_lock(&G);
            g_show = gen_seed(i, bits);
            g_cmd[3]++;
            pthread_mutex_unlock(&G);
        }
    (*env)->ReleaseStringUTFChars(env, jname, k);
}

JNIEXPORT jstring JNICALL JF(now)(JNIEnv *env, jclass cls) {
    char b[320];
    pthread_mutex_lock(&G);
    snprintf(b, sizeof b, "%s", g_now);
    pthread_mutex_unlock(&G);
    return (*env)->NewStringUTF(env, b);
}

/* samples from the Visualizer or the microphone, -1..1 */
JNIEXPORT void JNICALL JF(audio)(JNIEnv *env, jclass cls, jfloatArray pcm, jint n, jfloat rate, jfloat floor_) {
    float *x = (*env)->GetFloatArrayElements(env, pcm, NULL);
    audio_feed(x, n, rate, floor_);
    (*env)->ReleaseFloatArrayElements(env, pcm, x, JNI_ABORT);
}

/* bass, mid, treble, level, beat: for the meter in the settings */
JNIEXPORT jfloatArray JNICALL JF(audioLevels)(JNIEnv *env, jclass cls) {
    AudioState s = audio_get();
    float v[5] = {s.bass, s.mid, s.treble, s.level, s.beat};
    jfloatArray a = (*env)->NewFloatArray(env, 5);
    (*env)->SetFloatArrayRegion(env, a, 0, 5, v);
    return a;
}

/* "name|category" per kind; category: 0 abstract, 1 wallpaper, 2 simulation, 3 space, 4 labyrinth */
JNIEXPORT jobjectArray JNICALL JF(kinds)(JNIEnv *env, jclass cls) {
    int n = gen_kind_count();
    jobjectArray a = (*env)->NewObjectArray(env, n, (*env)->FindClass(env, "java/lang/String"), NULL);
    for (int i = 0; i < n; i++) {
        char b[96];
        snprintf(b, sizeof b, "%s|%d", gen_kind_name(i), gen_kind_cat(i));
        jstring s = (*env)->NewStringUTF(env, b);
        (*env)->SetObjectArrayElement(env, a, i, s);
        (*env)->DeleteLocalRef(env, s);
    }
    return a;
}
