/*
 * mira — living shader wallpaper for a second monitor under fwm.
 * `mira help` lists the commands.
 */
#define _GNU_SOURCE
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <glob.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include "audio.h"
#include "config.h"
#include "fwm.h"
#include "gen.h"
#include "gfx.h"
#include "png.h"
#include "sim.h"
#include "wall.h"
#include "music.h"
#include "weather.h"
#include "visitor.h"
#include "wl.h"

static char **g_argv;

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static uint64_t rng_s;
static uint64_t rnd64(void) {
    uint64_t z = (rng_s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static float rndf(void) { return (float)(rnd64() >> 40) / 16777216.0f; }

static void state_path(char *out, size_t n, const char *file) {
    const char *xdg = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    char dir[400];
    if (xdg && *xdg) snprintf(dir, sizeof dir, "%s/mira", xdg);
    else snprintf(dir, sizeof dir, "%s/.local/state/mira", home ? home : ".");
    for (char *p = dir + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(dir, 0755); *p = '/'; }
    mkdir(dir, 0755);
    snprintf(out, n, "%s/%s", dir, file);
}

static void runtime_path(char *out, size_t n, const char *file) {
    const char *r = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/mira.%s", r && *r ? r : "/tmp", file);
}

static int sim_index(int kind) { return gen_sim_index(kind); }

/* ---------- taste: per-kind weights learnt from likes and skips ---------- */

static void taste_load(float w[MAX_KINDS]) {
    for (int i = 0; i < MAX_KINDS; i++) w[i] = 1;
    char path[512];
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
    char path[512];
    state_path(path, sizeof path, "taste");
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (int k = 0; k < gen_kind_count(); k++) fprintf(f, "%s %.3f\n", gen_kind_name(k), w[k]);
    fclose(f);
}

static int load_favorites(uint64_t *seeds, int max) {
    char path[512];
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

/* Passive favourites are kept and can be shown by hand, but rotation never
 * picks or breeds them: `favorites` is what mira uses, `favorites.passive`
 * what it only remembers. Moving lines between them is all these do. */
static int read_lines(const char *path, char lines[][512], int max) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    while (n < max && fgets(lines[n], 512, f))
        if (strtoull(lines[n], NULL, 0)) n++;
    fclose(f);
    return n;
}

static int write_lines(const char *path, char lines[][512], int n, const char *mode) {
    FILE *f = fopen(path, mode);
    if (!f) { fprintf(stderr, "mira: cannot write %s\n", path); return -1; }
    for (int i = 0; i < n; i++) {
        fputs(lines[i], f);
        if (!strchr(lines[i], '\n')) fputc('\n', f);
    }
    fclose(f);
    return 0;
}

/* which: "all", a number from `mira favs`, or a seed */
static int move_favs(bool to_passive, const char *which) {
    static char from[256][512], keep[256][512], moved[256][512];
    char pf[512], pt[512];
    state_path(pf, sizeof pf, to_passive ? "favorites" : "favorites.passive");
    state_path(pt, sizeof pt, to_passive ? "favorites.passive" : "favorites");
    int n = read_lines(pf, from, 256), nk = 0, nm = 0;
    uint64_t seed = which ? strtoull(which, NULL, 0) : 0;
    bool all = !which || !strcmp(which, "all");
    bool byidx = !all && which[0] != '0' && seed > 0 && seed <= (uint64_t)n;
    for (int i = 0; i < n; i++) {
        bool m = all || (byidx ? (uint64_t)(i + 1) == seed : strtoull(from[i], NULL, 0) == seed);
        memcpy(m ? moved[nm++] : keep[nk++], from[i], 512);
    }
    if (!nm) { fprintf(stderr, "mira: nothing to move\n"); return 1; }
    if (write_lines(pt, moved, nm, "a") || write_lines(pf, keep, nk, "w")) return 1;
    printf("%d moved to %s favourites\n", nm, to_passive ? "passive" : "active");
    return 0;
}

static void list_favs(void) {
    static char l[256][512];
    const char *files[] = {"favorites", "favorites.passive"}, *names[] = {"active", "passive"};
    for (int k = 0; k < 2; k++) {
        char p[512];
        state_path(p, sizeof p, files[k]);
        int n = read_lines(p, l, 256);
        printf("%s (%d)%s\n", names[k], n, k ? ": kept, never picked or bred" : ": shown again and bred from");
        for (int i = 0; i < n; i++) printf("  %2d  %s%s", i + 1, l[i], strchr(l[i], '\n') ? "" : "\n");
    }
}

/* ---------- engine ---------- */

typedef struct {
    Config cfg;
    Gfx g;
    Fwm f;
    bool live;
    double t, clock;
    float P[16], PT[16];
    double next_wander;
    /* slots: 0 is shown, 1 is fading in */
    uint64_t seed[2];
    char desc[2][256];
    Sim *sim[2];
    bool trans;
    float mix;
    int style;
    double last_switch;
    char wall_path[1024];
    long long wall_mtime;
    char output[64];
    float taste[MAX_KINDS];
    /* inputs, smoothed */
    AudioState au;
    int beats_seen;
    float flash;
    float mouse[4];
    float ambw, ambcol[3], motion;
    float bright, speedmul;
    Overlay *ov;
    Visitor *vis;
    bool visit_now;
    Weather wx;
    float mpal[4][3], mlevel;
    uint64_t hist[64];
    int nhist;
    bool no_weather;
} Engine;

static void wall_sync(Engine *e, bool force) {
    char path[1024] = "";
    long long mt = 0;
    if (wall_find(e->output, e->cfg.wallpaper_path, path, sizeof path) == 0) {
        struct stat st;
        if (stat(path, &st) == 0) mt = (long long)st.st_mtime;
    }
    if (!force && !strcmp(path, e->wall_path) && mt == e->wall_mtime) return;
    snprintf(e->wall_path, sizeof e->wall_path, "%s", path);
    e->wall_mtime = mt;
    /* enough texels for the render, capped so a huge image does not eat VRAM */
    int w = e->g.rw, h = e->g.rh;
    if (w > 2560) { h = h * 2560 / w; w = 2560; }
    uint8_t *px = path[0] ? wall_decode(path, w, h) : NULL;
    if (!px) {
        if (path[0]) fprintf(stderr, "mira: could not decode %s, using a gradient\n", path);
        px = wall_fallback(e->f.pal, w, h);
    } else if (e->live) {
        fprintf(stderr, "mira: wallpaper %s\n", path);
    }
    if (px) gfx_set_wall(&e->g, px, w, h);
    free(px);
}

static int load_scene(Engine *e, int slot, uint64_t seed) {
    for (int tries = 0; tries < 8; tries++) {
        int kind = gen_seed_kind(seed);
        if (gen_is_sim(kind)) {
            Sim *s = sim_create(&e->g, sim_index(kind), seed, &e->cfg, e->desc[slot], sizeof e->desc[slot]);
            if (s) {
                gfx_unload(&e->g, slot);
                sim_destroy(e->sim[slot]);
                e->sim[slot] = s;
                e->seed[slot] = seed;
                return 0;
            }
            fprintf(stderr, "mira: %s cannot run here, picking another scene\n", gen_kind_name(kind));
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
            fprintf(stderr, "mira: scene 0x%016llx failed to compile (%s):\n%s\n", (unsigned long long)seed, info.desc, err);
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
    /* remember what was on screen, for mira prev */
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
    if (e->live) fprintf(stderr, "mira: -> 0x%016llx  %s\n", (unsigned long long)e->seed[1], e->desc[1]);
}

/* a kind drawn from config weights x learnt taste */
static int pick_kind(Engine *e) {
    float w[MAX_KINDS], tot = 0;
    int in_cat[GEN_CAT_COUNT] = {0};
    for (int k = 0; k < gen_kind_count(); k++) in_cat[gen_kind_cat(k)]++;
    for (int k = 0; k < gen_kind_count(); k++) {
        int cat = gen_kind_cat(k);
        float cw = cat == GEN_CAT_ABSTRACT ? e->cfg.w_abstract : cat == GEN_CAT_WALL ? e->cfg.w_wallpaper
                 : cat == GEN_CAT_SIM ? e->cfg.w_simulation : cat == GEN_CAT_SPACE ? e->cfg.w_space : e->cfg.w_labyrinth;
        if (gen_is_sim(k) && SIM_NEEDS_COMPUTE(sim_index(k)) && !e->g.es31) cw = 0;
        /* a group's share does not depend on how many kinds it has */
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
        if (e->live) fprintf(stderr, "mira: breeding 0x%016llx x 0x%016llx\n", (unsigned long long)a, (unsigned long long)b);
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

/* 0 by day, 1 deep in the night, an hour of dusk and of dawn in between */
static float night_factor(const Config *c) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    float h = tm.tm_hour + tm.tm_min / 60.0f;
    float len = fmodf(c->night_end - c->night_start + 48, 24);
    if (len <= 0) return 0;
    float into = fmodf(h - c->night_start + 48, 24);   /* hours since night began */
    if (into <= len) return fminf(fminf(into + 0.5f, len - into + 0.5f), 1.0f);
    return 0;
}

static float frame_energy(Engine *e) {
    return e->f.energy * e->cfg.r_window_events + e->au.level * e->cfg.r_audio_energy * 0.6f;
}

static void engine_step(Engine *e, double now, float dt) {
    Fwm *f = &e->f;
    Config *c = &e->cfg;
    if (e->live) fwm_update(f, now, dt);
    if (f->kick) {
        int n = (int)(3 * c->r_window_events + 0.5f);
        for (int i = 0; i < n; i++) e->PT[rnd64() & 15] = rndf();
        f->kick = false;
    }
    if (f->desktop_changed) {
        f->desktop_changed = false;
        if (c->r_desktops > 0 && rndf() < c->r_desktops) {
            /* every desktop has its own world for the day */
            uint64_t day = (uint64_t)time(NULL) / 86400;
            uint64_t keep = rng_s;
            rng_s = (day * 1000003ULL + (uint64_t)f->desktop * 7919ULL) ^ 0x6D697261ULL;
            uint64_t seed = gen_seed(pick_kind(e), rnd64());
            rng_s = keep;
            start_transition(e, seed, now);
        }
    }
    if (now >= e->next_wander) {
        for (int i = 0; i < 2; i++) {
            int k = (int)(rnd64() & 15);
            float v = e->PT[k] + (rndf() - 0.5f) * 0.6f;
            e->PT[k] = v < 0 ? -v : (v > 1 ? 2 - v : v);
        }
        e->next_wander = now + 3 + rndf() * 5;
    }

    if (e->live) {
        MusicState m = c->music ? music_get() : (MusicState){0};
        float target = m.playing ? c->music_palette : 0;
        e->mlevel += (target - e->mlevel) * (1 - expf(-dt * 0.5f));
        if (m.playing)
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 3; j++) e->mpal[i][j] += (m.pal[i][j] - e->mpal[i][j]) * (1 - expf(-dt * 0.7f));
    }
    if (c->audio && e->live) e->au = audio_get();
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

    float nf = c->time && e->live ? night_factor(c) : 0;
    e->bright = 1 + (c->night_brightness - 1) * nf;
    e->speedmul = 1 + (c->night_speed - 1) * nf;
    e->t += dt * c->speed * e->speedmul * (1 + energy * 1.2f);
    e->clock += dt;
    e->mouse[2] *= expf(-dt * 3);

    /* idle: scenes change every `duration`; in use: every `busy_duration` (0 = never) */
    float dur = now - f->last_event > c->idle ? c->duration : c->busy_duration;
    if (e->live && !e->trans && dur > 0 && now - e->last_switch > dur) start_transition(e, next_seed(e), now);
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
    in.nwin = fwm_pack(&e->f, in.win, in.wini);
    for (int i = 0; i < in.nwin; i++) in.wini[i][1] *= c->r_focus;
    /* r_theme blends fwm's palette with a neutral dusk */
    static const float neutral[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
    float th = fminf(fmaxf(c->r_theme, 0), 1);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) {
            in.pal[i][j] = neutral[i][j] + (e->f.pal[i][j] - neutral[i][j]) * th;
            in.pal[i][j] += (e->mpal[i][j] - in.pal[i][j]) * e->mlevel;
        }
    in.opacity = c->opacity;
    in.audio[0] = e->au.bass;
    in.audio[1] = e->au.mid;
    in.audio[2] = e->au.treble;
    in.audio[3] = e->au.level;
    in.beat = e->au.beat * c->r_beat;
    memcpy(in.mouse, e->mouse, sizeof in.mouse);
    in.react[0] = c->r_audio_bass;
    in.react[1] = c->r_audio_treble;
    in.react[2] = c->r_cursor;
    in.react[3] = c->r_windows;
    in.ambw = e->ambw * c->r_ambient_wallpaper;
    in.ambpic = c->ambient_picture;
    in.side = e->f.side;
    in.bright = e->bright;
    in.tint = e->g.amb_on ? c->r_ambient_color : 0;
    in.spark = e->au.treble * c->r_audio_treble;
    in.flash = e->flash * c->r_beat;
    memcpy(in.ambcol, e->ambcol, sizeof in.ambcol);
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
        visitor_draw(e->vis, &e->g, &in, e->live ? c->visitors : 0, !lab, dt);
    }
    if (!e->no_weather) {
        if (!e->ov) e->ov = overlay_create();
        if (e->ov) overlay_draw(e->ov, &e->g, &in, &e->wx, c->weather_piles, dt);
    }
}

static void engine_seed(Engine *e, uint64_t seed) {
    rng_s = seed ^ 0xA5A5A5A5DEADBEEFULL;
    for (int i = 0; i < 16; i++) e->P[i] = e->PT[i] = rndf();
    e->bright = e->speedmul = 1;
    for (int i = 0; i < 3; i++) e->ambcol[i] = 0.5f;
}

/* ---------- lag guard ----------
 * GPU timer queries tell how long mira's own frames take. Over budget, the
 * render scale steps down (then the fps); well under it for a while, they come
 * back. Separately, when other programs keep the GPU busy (a game), mira drops
 * to a few frames a second to leave it room. */

typedef struct {
    bool timer;
    GLuint q[4];
    bool pending[4];
    int head;
    bool measuring;
    float gpu_ms;
    float scale, fps;            /* in effect now */
    int over;                    /* consecutive evaluations over budget */
    double calm_since, next_eval, next_busy;
    char busy_path[256];
    float others;                /* other programs' GPU load, % (smoothed) */
    bool yielding;
} Guard;

static void guard_init(Guard *G, const Config *c, double now) {
    memset(G, 0, sizeof *G);
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    G->timer = ext && strstr(ext, "GL_EXT_disjoint_timer_query");
    if (G->timer) glGenQueries(4, G->q);
    G->scale = c->scale;
    G->fps = c->fps;
    G->calm_since = now;
    G->next_eval = now + 4;
    glob_t gb;
    if (glob("/sys/class/drm/card*/device/gpu_busy_percent", 0, NULL, &gb) == 0) {
        if (gb.gl_pathc) snprintf(G->busy_path, sizeof G->busy_path, "%s", gb.gl_pathv[0]);
        globfree(&gb);
    }
}

static void guard_begin(Guard *G) {
    G->measuring = G->timer && !G->pending[G->head];
    if (G->measuring) glBeginQuery(GL_TIME_ELAPSED_EXT, G->q[G->head]);
}

static void guard_end(Guard *G) {
    if (!G->measuring) return;
    glEndQuery(GL_TIME_ELAPSED_EXT);
    G->pending[G->head] = true;
    G->head = (G->head + 1) % 4;
}

static void guard_collect(Guard *G) {
    for (int i = 0; i < 4; i++) {
        if (!G->pending[i]) continue;
        GLuint avail = 0;
        glGetQueryObjectuiv(G->q[i], GL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) continue;
        GLuint ns = 0;
        glGetQueryObjectuiv(G->q[i], GL_QUERY_RESULT, &ns);
        G->pending[i] = false;
        GLint disjoint = 0;
        glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        if (!disjoint) G->gpu_ms += (ns / 1e6f - G->gpu_ms) * 0.08f;
    }
}

/* returns true when the render scale changed */
static bool guard_eval(Guard *G, const Config *c, double now, bool live_frames) {
    float old_scale = G->scale;
    if (!c->guard) {
        G->scale = c->scale;
        G->fps = c->fps;
        G->yielding = false;
        return G->scale != old_scale;
    }
    /* other programs' share of the GPU */
    if (c->guard_yield && G->busy_path[0] && now >= G->next_busy) {
        G->next_busy = now + 0.5;
        FILE *f = fopen(G->busy_path, "r");
        int busy = 0;
        if (f) { if (fscanf(f, "%d", &busy) != 1) busy = 0; fclose(f); }
        float own = live_frames ? G->gpu_ms * G->fps / 10.0f : 0;
        float others = busy - own;
        G->others += (others - G->others) * 0.15f;
    }
    if (now < G->next_eval) return false;
    G->next_eval = now + 2;

    bool was = G->yielding;
    if (!c->guard_yield) G->yielding = false;
    else if (!G->yielding && G->others > c->guard_yield_busy) G->yielding = true;
    else if (G->yielding && G->others < c->guard_yield_busy - 20) G->yielding = false;
    if (G->yielding != was)
        fprintf(stderr, "mira: guard: %s (other programs use ~%.0f%% of the GPU)\n",
                G->yielding ? "yielding the GPU" : "back to normal", G->others);

    if (!G->timer) return false;
    float budget = c->guard_budget;
    if (G->gpu_ms > budget) {
        G->calm_since = now;
        if (++G->over >= 2) {
            G->over = 0;
            if (G->scale > c->guard_min_scale + 0.01f) {
                float s = G->scale > 1.5f ? 1.5f : G->scale > 1.25f ? 1.25f : G->scale - 0.25f;
                if (s < c->guard_min_scale) s = c->guard_min_scale;
                G->gpu_ms *= (s * s) / (G->scale * G->scale);
                G->scale = s;
            } else if (G->fps > c->fps * 0.5f + 0.5f) {
                G->fps = fmaxf(c->fps * 0.5f, G->fps - 5);
            }
            fprintf(stderr, "mira: guard: frames took %.1f ms (budget %.0f) -> scale %.2f, %.0f fps\n",
                    G->gpu_ms, budget, G->scale, G->fps);
        }
    } else {
        G->over = 0;
        if (G->gpu_ms > budget * 0.45f) G->calm_since = now;
        if (now - G->calm_since > 20) {
            G->calm_since = now;
            if (G->fps < c->fps) G->fps = fminf(c->fps, G->fps + 5);
            else if (G->scale < c->scale) {
                float s = fminf(c->scale, G->scale + 0.25f);
                G->gpu_ms *= (s * s) / (G->scale * G->scale);
                G->scale = s;
            }
            if (G->fps != c->fps || G->scale != old_scale)
                fprintf(stderr, "mira: guard: room again -> scale %.2f, %.0f fps\n", G->scale, G->fps);
        }
    }
    /* config may have lowered the ceiling */
    if (G->scale > c->scale) G->scale = c->scale;
    if (G->fps > c->fps) G->fps = c->fps;
    return G->scale != old_scale;
}

static float guard_fps(const Guard *G, const Config *c) {
    return G->yielding ? fminf(c->guard_yield_fps, G->fps) : G->fps;
}

/* ---------- live ---------- */

static volatile sig_atomic_t sig_next, sig_fav, sig_quit;
static void on_sig(int s) {
    if (s == SIGUSR1) sig_next = 1;
    else if (s == SIGUSR2) sig_fav = 1;
    else sig_quit = s;
}
/* a crash leaves a line in the log instead of a silent dark monitor */
static void on_crash(int s) {
    const char *m = s == SIGSEGV ? "mira: crashed (segfault)\n" : s == SIGBUS ? "mira: crashed (bus error)\n"
                  : s == SIGFPE  ? "mira: crashed (arithmetic)\n" : "mira: crashed (abort)\n";
    ssize_t r = write(2, m, strlen(m));
    (void)r;
    signal(s, SIG_DFL);
    raise(s);
}

static void apply_live(Engine *e, Wl *wl, const Config *old) {
    Config *c = &e->cfg;
    wl_set_input(wl, c->r_cursor > 0);
    if (c->audio && (!old->audio || strcmp(c->audio_source, old->audio_source))) {
        if (old->audio) audio_stop();
        audio_start(c->audio_source, c->audio_gain);
    }
    if (!c->audio && old->audio) audio_stop();
    if (c->audio) audio_set_gain(c->audio_gain);
    if (c->ambient && !wl->cap.active) wl_capture_start(wl, c->mirror);
    if (!c->ambient && wl->cap.active) { wl_capture_stop(wl); e->g.amb_on = false; }
    if (c->music) music_start();
    else music_stop();
    if (strcmp(c->wallpaper_path, old->wallpaper_path)) wall_sync(e, true);
}

static int run_live(Config *cfg) {
    /* one mira at a time: a second would fight the first for the same monitor */
    char pidfile0[512];
    runtime_path(pidfile0, sizeof pidfile0, "pid");
    FILE *pf = fopen(pidfile0, "r");
    if (pf) {
        int other = 0;
        if (fscanf(pf, "%d", &other) != 1) other = 0;
        fclose(pf);
        if (other > 0 && other != getpid() && kill(other, 0) == 0) {
            fprintf(stderr, "mira: already running (pid %d)\n", other);
            return 1;
        }
    }
    Engine *e = calloc(1, sizeof *e);
    e->cfg = *cfg;
    e->live = true;
    long long cfg_mtime = config_mtime();
    Wl wl;
    if (wl_setup(&wl, cfg->output, cfg->opacity >= 1.0f) != 0) return 1;
    if (gfx_init_wayland(&e->g, wl.dpy, wl.egl, cfg->opacity < 1.0f) != 0) return 1;
    gfx_resize(&e->g, wl.w, wl.h, cfg->scale);
    double now = mono();
    fwm_init(&e->f, wl.name, cfg->mirror, now);
    snprintf(e->output, sizeof e->output, "%s", wl.name);
    taste_load(e->taste);
    wall_sync(e, true);
    Config none;
    memset(&none, 0, sizeof none);
    apply_live(e, &wl, &none);

    engine_seed(e, ((uint64_t)time(NULL) * 2654435761ULL) ^ ((uint64_t)getpid() << 32));
    if (load_scene(e, 0, cfg->seed ? cfg->seed : next_seed(e)) != 0) return 1;
    fprintf(stderr, "mira: on %s %dx%d (render %dx%d, %s), scene 0x%016llx  %s\n", wl.name, wl.w, wl.h, e->g.rw,
            e->g.rh, e->g.es31 ? "GLES 3.1" : "GLES 3.0, no slime", (unsigned long long)e->seed[0], e->desc[0]);
    e->last_switch = now;

    char pidfile[512], curfile[512];
    runtime_path(pidfile, sizeof pidfile, "pid");
    runtime_path(curfile, sizeof curfile, "current");
    pf = fopen(pidfile, "w");
    if (pf) { fprintf(pf, "%d\n", getpid()); fclose(pf); }

    struct sigaction sa = {0};
    sa.sa_handler = on_sig;
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGSEGV, on_crash);
    signal(SIGBUS, on_crash);
    signal(SIGFPE, on_crash);
    signal(SIGABRT, on_crash);

    Guard guard;
    guard_init(&guard, &e->cfg, now);
    double last = now, next_frame = now, next_wall = now + 3, next_cfg = now + 2;
    int clicks_seen = 0;
    uint64_t shown = 0;
    bool reexec = false;
    const char *why = NULL;
    while (!sig_quit && !wl.closed) {
        now = mono();
        if (sig_next) {
            sig_next = 0;
            char path[512];
            runtime_path(path, sizeof path, "show");
            uint64_t s = 0;
            FILE *sf = fopen(path, "r");
            bool back = false;
            if (sf) {
                char b[64];
                if (fgets(b, sizeof b, sf)) {
                    if (!strncmp(b, "prev", 4)) back = true;
                    else if (!strncmp(b, "visit", 5)) { e->visit_now = true; fclose(sf); unlink(path); continue; }
                    else s = strtoull(b, NULL, 0);
                }
                fclose(sf);
                unlink(path);
            }
            if (back) {
                finish_transition(e);
                if (e->nhist) {
                    uint64_t p = e->hist[--e->nhist];
                    start_transition(e, p, now);
                    e->nhist--;   /* start_transition pushed what we left; going back should not */
                    if (e->nhist < 0) e->nhist = 0;
                }
                continue;
            }
            /* moving on quickly from something is a vote against it */
            if (!s && e->cfg.taste && now - e->last_switch > 3 && now - e->last_switch < 30)
                skip(e, e->seed[e->trans ? 1 : 0]);
            start_transition(e, s ? s : next_seed(e), now);
        }
        if (sig_fav) {
            sig_fav = 0;
            char path[512];
            state_path(path, sizeof path, "favorites");
            FILE *ff = fopen(path, "a");
            int sl = e->trans ? 1 : 0;
            if (ff) { fprintf(ff, "0x%016llx  %s\n", (unsigned long long)e->seed[sl], e->desc[sl]); fclose(ff); }
            if (e->cfg.taste) like(e, e->seed[sl]);
            fprintf(stderr, "mira: saved 0x%016llx\n", (unsigned long long)e->seed[sl]);
        }
        if (now >= next_cfg) {
            Weather wx = weather_now(&e->cfg);
            if (wx.kind != e->wx.kind || fabsf(wx.amount - e->wx.amount) > 0.05f)
                fprintf(stderr, "mira: weather: %s\n", wx.kind == WX_NONE ? "clear" : wx.what);
            e->wx = wx;
        }
        if (now >= next_cfg) {
            next_cfg = now + 2;
            long long mt = config_mtime();
            if (mt != cfg_mtime) {
                cfg_mtime = mt;
                Config nc;
                config_defaults(&nc);
                config_load(&nc);
                if (strcmp(nc.output, e->cfg.output) || nc.scale != e->cfg.scale || nc.opacity != e->cfg.opacity ||
                    strcmp(nc.mirror, e->cfg.mirror)) {
                    fprintf(stderr, "mira: monitor or resolution changed, restarting\n");
                    reexec = true;
                    break;
                }
                Config old = e->cfg;
                e->cfg = nc;
                apply_live(e, &wl, &old);
                fprintf(stderr, "mira: config reloaded\n");
            }
        }
        if (guard_eval(&guard, &e->cfg, now, wl.frame_ready)) gfx_resize(&e->g, wl.w, wl.h, guard.scale);
        if (wl.resized) {
            wl.resized = false;
            gfx_resize(&e->g, wl.w, wl.h, guard.scale);
            wall_sync(e, true);
        }
        if (now >= next_wall) {
            wall_sync(e, false);
            next_wall = now + 3;
        }
        if (e->cfg.ambient) wl_capture_tick(&wl, now, e->cfg.ambient_fps);
        if (wl.cap.fresh) {
            wl.cap.fresh = false;
            gfx_set_amb(&e->g, wl.cap.small, wl.cap.sw, wl.cap.sh);
            e->motion += (wl.cap.motion - e->motion) * 0.35f;
        }
        {   /* pointer */
            float target = wl.ptr_in && e->cfg.r_cursor > 0 ? 1.0f : 0.0f;
            e->mouse[3] += (target - e->mouse[3]) * 0.15f;
            if (wl.ptr_in && wl.h > 0) {
                float px = (2 * wl.ptr_x - wl.w) / wl.h, py = (wl.h - 2 * wl.ptr_y) / wl.h;
                e->mouse[0] += (px - e->mouse[0]) * 0.4f;
                e->mouse[1] += (py - e->mouse[1]) * 0.4f;
            }
            if (wl.clicks != clicks_seen) {
                clicks_seen = wl.clicks;
                e->mouse[2] = 1;
                e->f.energy += 0.5f * e->cfg.r_cursor;
                e->f.last_event = now;
            }
        }
        if (wl.frame_ready && now >= next_frame) {
            float dt = (float)(now - last);
            if (dt > 0.1f) dt = 0.1f;
            last = now;
            /* is the mirrored monitor alive (a film playing), and what colour is it */
            float alive = fminf(fmaxf((e->motion - 0.02f) / 0.08f, 0), 1);
            e->ambw += (alive - e->ambw) * (1 - expf(-dt * (alive > e->ambw ? 0.8f : 0.2f)));
            if (e->g.amb_on)
                for (int k = 0; k < 3; k++) e->ambcol[k] += (wl.cap.avg[k] - e->ambcol[k]) * (1 - expf(-dt * 3));
            engine_step(e, now, dt);
            guard_collect(&guard);
            /* a crossfade draws two scenes at once: it passes, so it is not what the guard should judge by */
            if (!e->trans) guard_begin(&guard);
            else guard.measuring = false;
            engine_frame(e, dt);
            guard_end(&guard);
            wl_request_frame(&wl);
            gfx_present(&e->g);
            float fps = guard_fps(&guard, &e->cfg);
            next_frame += 1.0 / fps;
            if (next_frame < now) next_frame = now + 0.5 / fps;
            int sl = e->trans ? 1 : 0;
            if (e->seed[sl] != shown) {
                shown = e->seed[sl];
                FILE *cf = fopen(curfile, "w");
                if (cf) { fprintf(cf, "0x%016llx  %s\n", (unsigned long long)shown, e->desc[sl]); fclose(cf); }
            }
        } else if (!wl.frame_ready && now - last > 1.0) {
            /* hidden: keep fwm state sane without drawing */
            fwm_update(&e->f, now, (float)fmin(now - last, 1.0));
            last = now;
        }

        while (wl_display_prepare_read(wl.dpy) != 0) wl_display_dispatch_pending(wl.dpy);
        wl_display_flush(wl.dpy);
        struct pollfd pfd[2] = {{wl_display_get_fd(wl.dpy), POLLIN, 0}, {fwm_fd(&e->f), POLLIN, 0}};
        double wake = now + 1.0;
        if (wl.frame_ready && next_frame < wake) wake = next_frame;
        if (wl.cap.active && !wl.cap.frame && wl.cap.next < wake) wake = wl.cap.next;
        double wait = wake - mono();
        int timeout = wait <= 0 ? 0 : (int)(wait * 1000) + 1;
        int prc = poll(pfd, pfd[1].fd >= 0 ? 2 : 1, timeout);
        if (prc > 0 && (pfd[0].revents & POLLIN)) {
            if (wl_display_read_events(wl.dpy) < 0) { why = "lost the connection to the compositor"; break; }
        } else {
            wl_display_cancel_read(wl.dpy);
        }
        if (pfd[0].revents & (POLLERR | POLLHUP)) { why = "the compositor hung up"; break; }
        wl_display_dispatch_pending(wl.dpy);
        if (prc > 0 && pfd[1].fd >= 0 && (pfd[1].revents & (POLLIN | POLLHUP))) fwm_read(&e->f, mono());
    }
    if (!why && !sig_quit && wl.closed) {
        /* the monitor went away: a VT switch or sleep takes every output for a while.
         * Wait for it to come back and start over on it, instead of leaving it dark. */
        fprintf(stderr, "mira: %s went away, waiting for it to come back\n", wl.name);
        double since = mono();
        while (!sig_quit && !why) {
            if (wl_has_output(&wl, wl.name) && mono() - since > 2) { reexec = true; break; }
            while (wl_display_prepare_read(wl.dpy) != 0) wl_display_dispatch_pending(wl.dpy);
            wl_display_flush(wl.dpy);
            struct pollfd pfd = {wl_display_get_fd(wl.dpy), POLLIN, 0};
            int prc = poll(&pfd, 1, 1000);
            if (prc > 0 && (pfd.revents & POLLIN)) {
                if (wl_display_read_events(wl.dpy) < 0) { why = "lost the connection to the compositor"; break; }
            } else {
                wl_display_cancel_read(wl.dpy);
            }
            if (pfd.revents & (POLLERR | POLLHUP)) { why = "the compositor hung up"; break; }
            wl_display_dispatch_pending(wl.dpy);
        }
        if (reexec) why = "the monitor is back, starting over on it";
    }
    if (!why) why = sig_quit == SIGTERM ? "got SIGTERM" : sig_quit == SIGINT ? "got SIGINT" : sig_quit == SIGHUP ? "got SIGHUP"
                  : wl.closed ? "the monitor went away or the compositor closed the surface" : "asked to restart";
    fprintf(stderr, "mira: exiting: %s\n", why);
    /* only our own pid file: never pull it out from under another mira */
    pf = fopen(pidfile, "r");
    int owner = 0;
    if (pf) { if (fscanf(pf, "%d", &owner) != 1) owner = 0; fclose(pf); }
    if (owner == getpid()) { unlink(pidfile); unlink(curfile); }
    if (e->cfg.audio) audio_stop();
    music_stop();
    weather_stop();
    if (e->f.pid > 0) kill(e->f.pid, SIGTERM);
    wl_capture_stop(&wl);
    wl_teardown(&wl);
    if (reexec) {
        /* by its real path, so the restarted process is still called mira, not exe */
        char self[4096];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        if (n > 0) { self[n] = 0; execv(self, g_argv); }
        execv("/proc/self/exe", g_argv);
        perror("mira: restart");
        return 1;
    }
    return 0;
}

/* ---------- control ---------- */

static int running_pid(void) {
    char path[512];
    runtime_path(path, sizeof path, "pid");
    FILE *f = fopen(path, "r");
    int pid = 0;
    if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
    if (pid > 0 && kill(pid, 0) != 0) pid = 0;
    return pid;
}

static int send_sig(int sig) {
    int pid = running_pid();
    if (pid <= 0 || kill(pid, sig) != 0) { fprintf(stderr, "mira: not running\n"); return 1; }
    return 0;
}

/* monitors as the compositor names them, through a bare registry roundtrip */
typedef struct { char name[16][64], desc[16][128]; int w[16], h[16], n; } OutList;
static void ol_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp,
                    const char *mk, const char *md, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)tr;
}
static int ol_index(OutList *l, struct wl_output *o) { return (int)(intptr_t)wl_output_get_user_data(o) - 1; }
static void ol_mode(void *d, struct wl_output *o, uint32_t fl, int32_t w, int32_t h, int32_t r) {
    OutList *l = d;
    (void)r;
    int i = ol_index(l, o);
    if ((fl & WL_OUTPUT_MODE_CURRENT) && i >= 0) { l->w[i] = w; l->h[i] = h; }
}
static void ol_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void ol_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void ol_name(void *d, struct wl_output *o, const char *n) {
    OutList *l = d;
    int i = ol_index(l, o);
    if (i >= 0) snprintf(l->name[i], 64, "%s", n);
}
static void ol_desc(void *d, struct wl_output *o, const char *s) {
    OutList *l = d;
    int i = ol_index(l, o);
    if (i >= 0) snprintf(l->desc[i], 128, "%s", s);
}
static const struct wl_output_listener ol_lis = {ol_geom, ol_mode, ol_done, ol_scale, ol_name, ol_desc};
static void ol_global(void *d, struct wl_registry *r, uint32_t id, const char *iface, uint32_t ver) {
    OutList *l = d;
    if (strcmp(iface, wl_output_interface.name) || l->n >= 16 || ver < 4) return;
    struct wl_output *o = wl_registry_bind(r, id, &wl_output_interface, 4);
    wl_output_set_user_data(o, (void *)(intptr_t)(l->n + 1));
    l->n++;
    wl_output_add_listener(o, &ol_lis, l);
}
static void ol_remove(void *d, struct wl_registry *r, uint32_t id) { (void)d; (void)r; (void)id; }
static const struct wl_registry_listener ol_reg = {ol_global, ol_remove};

static int list_outputs(const Config *c) {
    struct wl_display *d = wl_display_connect(NULL);
    if (!d) { fprintf(stderr, "mira: no Wayland display\n"); return 1; }
    OutList l;
    memset(&l, 0, sizeof l);
    struct wl_registry *r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &ol_reg, &l);
    wl_display_roundtrip(d);
    wl_display_roundtrip(d);
    for (int i = 0; i < l.n; i++)
        printf("%s %-10s %5dx%-5d %s\n", !strcmp(l.name[i], c->output) ? "*" : " ", l.name[i], l.w[i], l.h[i], l.desc[i]);
    wl_display_disconnect(d);
    printf("\n* = mira's monitor (output in the config; empty = the smallest one). Move it: mira output NAME\n");
    return 0;
}

static int set_output(const char *name) {
    char v[128];
    snprintf(v, sizeof v, "\"%s\"", name);
    if (config_set("general", "output", v) != 0) { fprintf(stderr, "mira: cannot write %s\n", config_path()); return 1; }
    printf("mira: output = \"%s\" in %s%s\n", name, config_path(), running_pid() ? "; the running mira moves there in ~2 s" : "");
    return 0;
}

/* mira on/off KIND|abstract|wallpaper|simulation|space|labyrinth ... */
static int switch_kinds(int argc, char **argv, bool on) {
    int bad = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        int rc = -2;
        if (!strcmp(a, "abstract") || !strcmp(a, "wallpaper") || !strcmp(a, "simulation") || !strcmp(a, "space") ||
            !strcmp(a, "labyrinth"))
            rc = config_set("scenes", a, on ? "1.0" : "0");
        else if (!strcmp(a, "visitors"))
            rc = config_set("scenes", a, on ? "300" : "0");
        else
            for (int k = 0; k < gen_kind_count(); k++)
                if (!strcmp(a, gen_kind_name(k))) rc = config_set("families", a, on ? "true" : "false");
        if (rc == -2) { fprintf(stderr, "mira: no kind or group '%s' (see mira kinds)\n", a); bad++; }
        else if (rc != 0) { fprintf(stderr, "mira: cannot write %s\n", config_path()); return 1; }
        else printf("mira: %s %s\n", a, on ? "on" : "off");
    }
    if (argc < 3) { fprintf(stderr, "usage: mira %s KIND|abstract|wallpaper|simulation|space|labyrinth ...\n", on ? "on" : "off"); return 2; }
    return bad ? 1 : 0;
}

/* ---------- offline ---------- */

static void sim_run(Engine *e, float secs) {
    int frames = (int)(secs * 30);
    for (int i = 0; i < frames; i++) {
        engine_step(e, i / 30.0, 1.0f / 30);
        engine_frame(e, 1.0f / 30);
    }
}

static int offline_init(Engine *e, Config *cfg, int w, int h, float scale) {
    e->cfg = *cfg;
    e->live = false;
    if (gfx_init_offscreen(&e->g) != 0) return -1;
    gfx_resize(&e->g, w, h, scale);
    fwm_fake(&e->f);
    snprintf(e->output, sizeof e->output, "%s", cfg->output);
    for (int i = 0; i < MAX_KINDS; i++) e->taste[i] = 1;
    wall_sync(e, true);
    return 0;
}

static uint64_t parse_kind_or_seed(const char *a) {
    for (int k = 0; k < gen_kind_count(); k++)
        if (!strcmp(a, gen_kind_name(k))) return gen_seed(k, rnd64());
    /* a group: any kind of it, chosen at random */
    static const char *cats[] = {"abstract", "wallpaper", "simulation", "space", "labyrinth"};
    for (int c = 0; c < 5; c++)
        if (!strcmp(a, cats[c])) {
            int pick = -1, n = 0;
            for (int k = 0; k < gen_kind_count(); k++)
                if (gen_kind_cat(k) == c && rnd64() % (uint64_t)++n == 0) pick = k;
            if (pick >= 0) return gen_seed(pick, rnd64());
        }
    return strtoull(a, NULL, 0);
}

static bool shot_visit;

static int run_shot(Config *cfg, uint64_t seed, float secs, const char *out, int w, int h) {
    Engine *e = calloc(1, sizeof *e);
    if (offline_init(e, cfg, w, h, cfg->scale) != 0) return 1;
    e->visit_now = shot_visit;
    e->wx = weather_now(cfg);
    engine_seed(e, seed);
    if (load_scene(e, 0, seed) != 0) return 1;
    sim_run(e, secs);
    uint8_t *px = malloc((size_t)w * h * 4);
    gfx_read(&e->g, px);
    png_write_rgba(out, px, w, h, 1);
    printf("0x%016llx  %s  -> %s\n", (unsigned long long)e->seed[0], e->desc[0], out);
    return 0;
}

/* renders a scene to a video file through ffmpeg */
static int run_record(Config *cfg, uint64_t seed, float secs, const char *out, int w, int h, int fps) {
    if (strchr(out, '\'')) { fprintf(stderr, "mira: no quotes in the file name, please\n"); return 2; }
    Engine *e = calloc(1, sizeof *e);
    if (offline_init(e, cfg, w, h, cfg->scale) != 0) return 1;
    e->f.ntr = 0;   /* no pretend windows bending the picture */
    e->wx = weather_now(cfg);
    engine_seed(e, seed);
    if (load_scene(e, 0, seed) != 0) return 1;
    /* let the scene settle before the first recorded frame */
    sim_run(e, 4);
    char cmd[1024];
    snprintf(cmd, sizeof cmd,
             "ffmpeg -v error -y -f rawvideo -pix_fmt rgba -s %dx%d -r %d -i - -vf vflip "
             "-c:v libx264 -preset medium -crf 17 -pix_fmt yuv420p -movflags +faststart '%s'",
             w, h, fps, out);
    FILE *p = popen(cmd, "w");
    if (!p) { perror("mira: ffmpeg"); return 1; }
    uint8_t *px = malloc((size_t)w * h * 4);
    int frames = (int)(secs * fps);
    for (int i = 0; i < frames; i++) {
        engine_step(e, 4 + (double)i / fps, 1.0f / fps);
        engine_frame(e, 1.0f / fps);
        gfx_read(&e->g, px);
        if (fwrite(px, 1, (size_t)w * h * 4, p) != (size_t)w * h * 4) { fprintf(stderr, "mira: ffmpeg stopped\n"); break; }
        if (i % fps == 0) { fprintf(stderr, "\rmira: %d/%d s", i / fps, (int)secs); fflush(stderr); }
    }
    fprintf(stderr, "\n");
    int rc = pclose(p);
    free(px);
    if (rc != 0) { fprintf(stderr, "mira: ffmpeg failed\n"); return 1; }
    printf("0x%016llx  %s  -> %s\n", (unsigned long long)e->seed[0], e->desc[0], out);
    return 0;
}

static int run_sheet(Config *cfg, int n, uint64_t start, const char *out, float secs, const char *only) {
    int cols = n <= 4 ? n : (n <= 9 ? 3 : 4);
    int rows = (n + cols - 1) / cols;
    int cw = 456, ch = 256, gap = 4;
    int W = cols * cw + (cols - 1) * gap, H = rows * ch + (rows - 1) * gap;
    uint8_t *sheet = calloc((size_t)W * H, 4);
    uint8_t *px = malloc((size_t)cw * ch * 4);
    Engine *e = calloc(1, sizeof *e);
    if (offline_init(e, cfg, cw, ch, 1.0f) != 0) return 1;
    e->no_weather = true;
    rng_s = start;
    for (int i = 0; i < n; i++) {
        uint64_t seed = only ? parse_kind_or_seed(only) : next_seed(e);
        uint64_t keep = rng_s;
        gfx_resize(&e->g, cw, ch, 1.0f);   /* fresh feedback for each cell */
        sim_destroy(e->sim[0]);
        e->sim[0] = NULL;
        e->trans = false;
        engine_seed(e, seed);
        e->t = e->clock = 0;
        if (load_scene(e, 0, seed) == 0) {
            sim_run(e, secs);
            gfx_read(&e->g, px);
            int cx = (i % cols) * (cw + gap), cy = (i / cols) * (ch + gap);
            for (int y = 0; y < ch; y++)
                memcpy(sheet + ((size_t)(cy + y) * W + cx) * 4, px + (size_t)(ch - 1 - y) * cw * 4, (size_t)cw * 4);
            printf("%2d  0x%016llx  %s\n", i, (unsigned long long)e->seed[0], e->desc[0]);
        }
        rng_s = keep;
    }
    for (size_t i = 0; i < (size_t)W * H; i++) sheet[i * 4 + 3] = 255;
    png_write_rgba(out, sheet, W, H, 0);
    printf("-> %s\n", out);
    return 0;
}

static int run_check(Config *cfg, int n, uint64_t start) {
    Engine *e = calloc(1, sizeof *e);
    if (offline_init(e, cfg, 64, 64, 1.0f) != 0) return 1;
    if (!overlay_create()) { printf("FAIL weather overlay\n"); return 1; }
    rng_s = start;
    int bad = 0, done = 0;
    char err[8192];
    while (done < n) {
        int kind = (int)(rnd64() % (uint64_t)gen_kind_count());
        if (gen_is_sim(kind)) continue;
        uint64_t seed = gen_seed(kind, rnd64());
        SceneInfo info;
        char *src = gen_scene(seed, &info);
        if (gfx_load(&e->g, 0, src, err, sizeof err) != 0) {
            bad++;
            printf("FAIL 0x%016llx  %s\n%s\n", (unsigned long long)seed, info.desc, err);
        }
        free(src);
        done++;
    }
    for (int k = 0; k < gen_kind_count(); k++) {
        if (!gen_is_sim(k)) continue;
        char d[256];
        Sim *s = sim_create(&e->g, sim_index(k), rnd64(), cfg, d, sizeof d);
        if (!s) { bad++; printf("FAIL %s\n", gen_kind_name(k)); continue; }
        FrameIn in;
        memset(&in, 0, sizeof in);
        in.bright = 1;
        sim_frame(s, &e->g, 0, &in, 1.0f / 30);
        sim_destroy(s);
        printf("ok   %s: %s\n", gen_kind_name(k), d);
    }
    printf("%d shader scenes, %d failures\n", n, bad);
    return bad ? 1 : 0;
}

static void usage(void) {
    printf("mira — living wallpaper for the second monitor\n\n"
           "  mira                 run\n"
           "  mira next            new scene (skipping one quickly tells mira you did not like it)\n"
           "  mira prev            back to the scene before\n"
           "  mira fav             like the current scene: saved, shown again, bred from\n"
           "  mira pfav            a passive like: keep the scene, change nothing\n"
           "  mira favs            list favourites, active and passive\n"
           "  mira passive [N|SEED|all]  keep favourites but stop showing and breeding them\n"
           "  mira active [N|SEED|all]   put passive favourites back into rotation\n"
           "  mira show SEED|KIND  crossfade to a seed, a kind or a group (mira show ice, mira show space)\n"
           "  mira now             what is on screen\n"
           "  mira outputs         list monitors\n"
           "  mira output NAME     move mira to that monitor\n"
           "  mira config [--force]  write the commented config with every setting\n"
           "  mira kinds           every kind of scene, on or off, and what mira learnt you like\n"
           "  mira off KIND...     never show these (a kind, or abstract / wallpaper / simulation / space)\n"
           "  mira on KIND...      show them again\n"
           "  mira weather MODE    auto / snow / rain / storm / off / toggle\n"
           "  mira set SECTION KEY VALUE   change any setting from the shell\n"
           "  mira shot [SEED|KIND] [-t SEC] [-o FILE] [-s WxH] [--visit]   render offscreen to PNG\n"
           "  mira visit           a paper visitor from the labyrinth now (mira off visitors stops them)\n"
           "  mira record [now|SEED|KIND] [-t SEC] [-s WxH] [--phone] [--fps N] [-o FILE.mp4]\n"
           "                       record a scene to video (--phone = 1080x2400 portrait)\n"
           "  mira sheet [N] [SEED] [FILE] [KIND]                 contact sheet\n"
           "  mira check [N]       compile N scenes and run every simulation\n\n"
           "config: %s\n", config_path());
}

int main(int argc, char **argv) {
    g_argv = argv;
    Config cfg;
    config_defaults(&cfg);
    config_load(&cfg);
    rng_s = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 20);
    const char *cmd = argc > 1 ? argv[1] : "run";

    if (!strcmp(cmd, "run")) return run_live(&cfg);
    if (!strcmp(cmd, "help") || !strcmp(cmd, "-h") || !strcmp(cmd, "--help")) { usage(); return 0; }
    if (!strcmp(cmd, "next")) return send_sig(SIGUSR1);
    if (!strcmp(cmd, "prev")) {
        char path[512];
        runtime_path(path, sizeof path, "show");
        FILE *f = fopen(path, "w");
        if (f) { fputs("prev\n", f); fclose(f); }
        return send_sig(SIGUSR1);
    }
    if (!strcmp(cmd, "visit")) {
        char path[512];
        runtime_path(path, sizeof path, "show");
        FILE *f = fopen(path, "w");
        if (f) { fputs("visit\n", f); fclose(f); }
        return send_sig(SIGUSR1);
    }
    if (!strcmp(cmd, "fav")) return send_sig(SIGUSR2);
    if (!strcmp(cmd, "favs")) { list_favs(); return 0; }
    /* a passive like: remembered, but neither rotation nor taste hears of it */
    if (!strcmp(cmd, "pfav")) {
        char path[512];
        static char line[1][512];
        runtime_path(path, sizeof path, "current");
        if (read_lines(path, line, 1) != 1) { fprintf(stderr, "mira: not running\n"); return 1; }
        state_path(path, sizeof path, "favorites.passive");
        static char have[256][512];
        int n = read_lines(path, have, 256);
        for (int i = 0; i < n; i++)
            if (strtoull(have[i], NULL, 0) == strtoull(line[0], NULL, 0)) { printf("already kept\n"); return 0; }
        if (write_lines(path, line, 1, "a")) return 1;
        printf("kept %.18s\n", line[0]);
        return 0;
    }
    if (!strcmp(cmd, "passive")) return move_favs(true, argc > 2 ? argv[2] : NULL);
    if (!strcmp(cmd, "active")) return move_favs(false, argc > 2 ? argv[2] : NULL);
    if (!strcmp(cmd, "show")) {
        if (argc < 3) { fprintf(stderr, "usage: mira show SEED|KIND\n"); return 2; }
        char path[512];
        runtime_path(path, sizeof path, "show");
        FILE *f = fopen(path, "w");
        if (f) { fprintf(f, "0x%016llx\n", (unsigned long long)parse_kind_or_seed(argv[2])); fclose(f); }
        return send_sig(SIGUSR1);
    }
    if (!strcmp(cmd, "now")) {
        char path[512], line[512];
        runtime_path(path, sizeof path, "current");
        FILE *f = fopen(path, "r");
        if (!f || !fgets(line, sizeof line, f)) { fprintf(stderr, "mira: not running\n"); return 1; }
        fputs(line, stdout);
        fclose(f);
        return 0;
    }
    if (!strcmp(cmd, "outputs")) return list_outputs(&cfg);
    if (!strcmp(cmd, "on")) return switch_kinds(argc, argv, true);
    if (!strcmp(cmd, "weather")) {
        static const char *modes[] = {"auto", "snow", "rain", "storm", "off"};
        const char *m = argc > 2 ? argv[2] : NULL;
        if (m && !strcmp(m, "toggle")) m = strcmp(cfg.weather_mode, "off") ? "off" : "auto";
        bool ok = false;
        for (int i = 0; m && i < 5; i++) ok |= !strcmp(m, modes[i]);
        if (!ok) {
            printf("weather now: %s\nusage: mira weather auto|snow|rain|storm|off|toggle\n", cfg.weather_mode);
            return m ? 2 : 0;
        }
        char v[32];
        snprintf(v, sizeof v, "\"%s\"", m);
        if (config_set("weather", "mode", v) != 0) return 1;
        printf("mira: weather %s\n", m);
        return 0;
    }
    if (!strcmp(cmd, "set")) {
        if (argc < 5) { fprintf(stderr, "usage: mira set SECTION KEY VALUE   (strings in quotes: '\"text\"')\n"); return 2; }
        if (config_set(argv[2], argv[3], argv[4]) != 0) return 1;
        printf("mira: [%s] %s = %s\n", argv[2], argv[3], argv[4]);
        return 0;
    }
    if (!strcmp(cmd, "off")) return switch_kinds(argc, argv, false);
    if (!strcmp(cmd, "output")) return argc < 3 ? list_outputs(&cfg) : set_output(argv[2]);
    if (!strcmp(cmd, "config")) {
        const char *path = config_path();
        if (!(argc > 2 && !strcmp(argv[2], "--force")) && access(path, F_OK) == 0) {
            printf("mira: %s exists; `mira config --force` replaces it with the defaults\n", path);
            return 0;
        }
        if (config_write_template(path) != 0) { fprintf(stderr, "mira: cannot write %s\n", path); return 1; }
        printf("mira: wrote %s\n", path);
        return 0;
    }
    if (!strcmp(cmd, "kinds")) {
        float t[MAX_KINDS];
        taste_load(t);
        const char *cats[] = {"abstract", "wallpaper", "simulation", "space", "labyrinth"};
        for (int k = 0; k < gen_kind_count(); k++)
        {
            int c = gen_kind_cat(k);
            float gw = c == GEN_CAT_ABSTRACT ? cfg.w_abstract : c == GEN_CAT_WALL ? cfg.w_wallpaper
                     : c == GEN_CAT_SIM ? cfg.w_simulation : c == GEN_CAT_SPACE ? cfg.w_space : cfg.w_labyrinth;
            const char *st = cfg.family[k] <= 0 || gw <= 0 ? "off" : cfg.family[k] == 1 ? "on" : "on x";
            printf("%-13s %-10s %s", gen_kind_name(k), cats[c], st);
            if (!strcmp(st, "on x")) printf("%.2g", cfg.family[k]);
            printf("%*s taste %.2f\n", !strcmp(st, "on x") ? 2 : 5, "", t[k]);
        }
        return 0;
    }
    if (!strcmp(cmd, "shot")) {
        uint64_t seed = 0;
        float secs = 8;
        const char *out = "mira.png";
        int w = 1366, h = 768;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = strtof(argv[++i], NULL);
            else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
            else if (!strcmp(argv[i], "-s") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
            else if (!strcmp(argv[i], "--visit")) shot_visit = true;
            else seed = parse_kind_or_seed(argv[i]);
        }
        if (!seed) seed = gen_seed((int)(rnd64() % (uint64_t)gen_kind_count()), rnd64());
        return run_shot(&cfg, seed, secs, out, w, h);
    }
    if (!strcmp(cmd, "record")) {
        uint64_t seed = 0;
        float secs = 30;
        const char *out = "mira.mp4";
        int w = 1920, h = 1080, fps = 30;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = strtof(argv[++i], NULL);
            else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
            else if (!strcmp(argv[i], "-s") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
            else if (!strcmp(argv[i], "--fps") && i + 1 < argc) fps = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--phone")) { w = 1080; h = 2400; }
            else if (!strcmp(argv[i], "now")) {
                char path[512], line[512];
                runtime_path(path, sizeof path, "current");
                FILE *f = fopen(path, "r");
                if (f && fgets(line, sizeof line, f)) seed = strtoull(line, NULL, 0);
                if (f) fclose(f);
                if (!seed) { fprintf(stderr, "mira: not running, nothing is on screen\n"); return 1; }
            } else seed = parse_kind_or_seed(argv[i]);
        }
        w &= ~1;
        h &= ~1;
        if (fps < 1) fps = 30;
        if (!seed) seed = gen_seed((int)(rnd64() % (uint64_t)gen_kind_count()), rnd64());
        return run_record(&cfg, seed, secs, out, w, h, fps);
    }
    if (!strcmp(cmd, "sheet")) {
        int n = argc > 2 ? atoi(argv[2]) : 12;
        uint64_t s = argc > 3 ? strtoull(argv[3], NULL, 0) : (uint64_t)time(NULL);
        const char *out = argc > 4 ? argv[4] : "mira-sheet.png";
        const char *only = argc > 5 ? argv[5] : NULL;
        if (n < 1) n = 1;
        if (n > 32) n = 32;
        return run_sheet(&cfg, n, s, out, 6, only);
    }
    if (!strcmp(cmd, "check")) {
        int n = argc > 2 ? atoi(argv[2]) : 300;
        uint64_t s = argc > 3 ? strtoull(argv[3], NULL, 0) : 1;
        return run_check(&cfg, n, s);
    }
    usage();
    return 2;
}
