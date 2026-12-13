/*
 * mira — living shader wallpaper for a second monitor under fwm.
 *
 *   mira                 run on the configured monitor
 *   mira next            crossfade to a new random scene
 *   mira show SEED       crossfade to a given scene
 *   mira fav             save the current scene to favourites
 *   mira shot [SEED] [-t SEC] [-o FILE] [-s WxH]   render a frame offscreen
 *   mira sheet [N] [SEED]                          contact sheet of N scenes
 *   mira check [N] [SEED]                          compile N scenes, report failures
 */
#define _GNU_SOURCE
#include <errno.h>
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

#include "config.h"
#include "fwm.h"
#include "gen.h"
#include "gfx.h"
#include "png.h"
#include "wall.h"
#include "wl.h"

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
    char tmp[400];
    snprintf(tmp, sizeof tmp, "%s", dir);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
    snprintf(out, n, "%s/%s", dir, file);
}

static void runtime_path(char *out, size_t n, const char *file) {
    const char *r = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/mira.%s", r && *r ? r : "/tmp", file);
}

/* ---------- engine ---------- */

typedef struct {
    Config cfg;
    Gfx g;
    Fwm f;
    bool live;
    double t;
    float P[16], PT[16];
    double next_wander;
    uint64_t seed_cur, seed_next;
    SceneInfo info_cur, info_next;
    bool trans;
    float mix;
    int style;
    double last_switch;
    double clock;
    char wall_path[1024];
    long long wall_mtime;
    char output[64];
} Engine;

/* (Re)loads the wallpaper if the path or the file changed. */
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

static int load_scene(Engine *e, int slot, uint64_t seed, SceneInfo *info, uint64_t *used) {
    char err[4096];
    for (int tries = 0; tries < 8; tries++,
             seed = ((seed * 6364136223846793005ULL + 1442695040888963407ULL) & ~GEN_WALL_BIT) | (seed & GEN_WALL_BIT)) {
        char *src = gen_scene(seed, info);
        int rc = gfx_load(&e->g, slot, src, err, sizeof err);
        if (rc == 0) { free(src); *used = seed; return 0; }
        fprintf(stderr, "mira: scene 0x%016llx failed to compile (%s):\n%s\n", (unsigned long long)seed, info->desc, err);
        free(src);
    }
    return -1;
}

static void finish_transition(Engine *e) {
    if (!e->trans) return;
    gfx_promote(&e->g);
    e->seed_cur = e->seed_next;
    e->info_cur = e->info_next;
    e->trans = false;
    e->mix = 0;
}

static void start_transition(Engine *e, uint64_t seed, double now) {
    finish_transition(e);
    uint64_t used;
    if (load_scene(e, 1, seed, &e->info_next, &used) != 0) return;
    e->seed_next = used;
    e->trans = true;
    e->mix = 0;
    e->style = (int)(rnd64() % 4);
    e->last_switch = now;
    /* a new world deserves new numbers */
    for (int i = 0; i < 16; i++) e->PT[i] = rndf();
    if (e->live) fprintf(stderr, "mira: -> 0x%016llx  %s\n", (unsigned long long)used, e->info_next.desc);
}

static uint64_t pick_favorite(void) {
    char path[512];
    state_path(path, sizeof path, "favorites");
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    uint64_t seeds[256];
    int n = 0;
    char line[512];
    while (n < 256 && fgets(line, sizeof line, f)) {
        uint64_t s = strtoull(line, NULL, 0);
        if (s) seeds[n++] = s;
    }
    fclose(f);
    return n ? seeds[rnd64() % n] : 0;
}

static uint64_t random_seed(Engine *e) {
    if (e->cfg.favorites > 0 && rndf() < e->cfg.favorites) {
        uint64_t s = pick_favorite();
        if (s && s != e->seed_cur) return s;
    }
    return gen_make_seed(rnd64(), e->cfg.wallpaper);
}

static void engine_step(Engine *e, double now, float dt) {
    Fwm *f = &e->f;
    if (e->live) fwm_update(f, now, dt);
    if (f->kick) {
        for (int i = 0; i < 3; i++) e->PT[rnd64() & 15] = rndf();
        f->kick = false;
    }
    if (f->desktop_changed) {
        f->desktop_changed = false;
        /* every desktop has its own world for the day */
        uint64_t day = (uint64_t)time(NULL) / 86400;
        uint64_t s = (day * 1000003ULL + (uint64_t)f->desktop * 7919ULL) ^ 0x6D697261ULL;
        s ^= s >> 31; s *= 0x9E3779B97F4A7C15ULL;
        start_transition(e, gen_make_seed(s, e->cfg.wallpaper), now);
    }
    if (now >= e->next_wander) {
        for (int i = 0; i < 2; i++) {
            int k = (int)(rnd64() & 15);
            float v = e->PT[k] + (rndf() - 0.5f) * 0.6f;
            e->PT[k] = v < 0 ? -v : (v > 1 ? 2 - v : v);
        }
        e->next_wander = now + 3 + rndf() * 5;
    }
    float pr = 1 - expf(-dt * (0.12f + f->energy * 0.5f));
    for (int i = 0; i < 16; i++) e->P[i] += (e->PT[i] - e->P[i]) * pr;
    e->t += dt * e->cfg.speed * (1 + f->energy * 1.2f);
    e->clock += dt;

    if (e->live && !e->trans && now - f->last_event > e->cfg.idle && now - e->last_switch > e->cfg.scene)
        start_transition(e, random_seed(e), now);
    if (e->trans) {
        e->mix += dt / e->cfg.transition;
        if (e->mix >= 1) finish_transition(e);
    }
}

static void engine_frame(Engine *e) {
    FrameIn in;
    memset(&in, 0, sizeof in);
    in.t = (float)fmod(e->t, 3600.0);
    in.energy = e->f.energy;
    in.mix = e->mix;
    in.clock = (float)fmod(e->clock, 1000.0);
    in.style = e->style;
    memcpy(in.P, e->P, sizeof in.P);
    in.nwin = fwm_pack(&e->f, in.win, in.wini);
    memcpy(in.pal, e->f.pal, sizeof in.pal);
    in.opacity = e->cfg.opacity;
    gfx_render(&e->g, &in, e->trans);
}

static void engine_seed(Engine *e, uint64_t seed) {
    rng_s = seed ^ 0xA5A5A5A5DEADBEEFULL;
    for (int i = 0; i < 16; i++) e->P[i] = e->PT[i] = rndf();
}

/* ---------- live ---------- */

static volatile sig_atomic_t sig_next, sig_fav, sig_quit;
static void on_sig(int s) {
    if (s == SIGUSR1) sig_next = 1;
    else if (s == SIGUSR2) sig_fav = 1;
    else sig_quit = 1;
}

static int run_live(Config *cfg) {
    Engine *e = calloc(1, sizeof *e);
    e->cfg = *cfg;
    e->live = true;
    Wl wl;
    if (wl_setup(&wl, cfg->output, cfg->opacity >= 1.0f) != 0) return 1;
    if (gfx_init_wayland(&e->g, wl.dpy, wl.egl, cfg->opacity < 1.0f) != 0) return 1;
    gfx_resize(&e->g, wl.w, wl.h, cfg->scale);
    double now = mono();
    fwm_init(&e->f, wl.name, cfg->mirror, now);
    snprintf(e->output, sizeof e->output, "%s", wl.name);
    wall_sync(e, true);
    double next_wall = now + 3;

    uint64_t seed = cfg->seed ? cfg->seed : ((uint64_t)time(NULL) * 2654435761ULL) ^ ((uint64_t)getpid() << 32);
    engine_seed(e, seed);
    if (load_scene(e, 0, cfg->seed ? cfg->seed : gen_make_seed(rnd64(), cfg->wallpaper), &e->info_cur, &e->seed_cur) != 0) return 1;
    fprintf(stderr, "mira: on %s %dx%d (render %dx%d), scene 0x%016llx  %s\n", wl.name, wl.w, wl.h, e->g.rw,
            e->g.rh, (unsigned long long)e->seed_cur, e->info_cur.desc);
    e->last_switch = now;

    char pidfile[512];
    runtime_path(pidfile, sizeof pidfile, "pid");
    FILE *pf = fopen(pidfile, "w");
    if (pf) { fprintf(pf, "%d\n", getpid()); fclose(pf); }

    struct sigaction sa = {0};
    sa.sa_handler = on_sig;
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    double last = now, next_frame = now;
    double period = 1.0 / cfg->fps;
    while (!sig_quit && !wl.closed) {
        now = mono();
        if (sig_next) {
            sig_next = 0;
            char path[512];
            runtime_path(path, sizeof path, "show");
            uint64_t s = 0;
            FILE *sf = fopen(path, "r");
            if (sf) { char b[64]; if (fgets(b, sizeof b, sf)) s = strtoull(b, NULL, 0); fclose(sf); unlink(path); }
            start_transition(e, s ? s : gen_make_seed(rnd64(), cfg->wallpaper), now);
        }
        if (sig_fav) {
            sig_fav = 0;
            char path[512];
            state_path(path, sizeof path, "favorites");
            FILE *ff = fopen(path, "a");
            uint64_t s = e->trans ? e->seed_next : e->seed_cur;
            const char *d = e->trans ? e->info_next.desc : e->info_cur.desc;
            if (ff) { fprintf(ff, "0x%016llx  %s\n", (unsigned long long)s, d); fclose(ff); }
            fprintf(stderr, "mira: saved 0x%016llx\n", (unsigned long long)s);
        }
        if (wl.resized) {
            wl.resized = false;
            gfx_resize(&e->g, wl.w, wl.h, cfg->scale);
            wall_sync(e, true);
        }
        if (now >= next_wall) {
            wall_sync(e, false);
            next_wall = now + 3;
        }
        if (wl.frame_ready && now >= next_frame) {
            float dt = (float)(now - last);
            if (dt > 0.1f) dt = 0.1f;
            last = now;
            engine_step(e, now, dt);
            engine_frame(e);
            wl_request_frame(&wl);
            gfx_present(&e->g);
            next_frame += period;
            if (next_frame < now) next_frame = now + period * 0.5;
        } else if (!wl.frame_ready && now - last > 1.0) {
            /* hidden: keep fwm state and the clock sane without drawing */
            float dt = (float)(now - last);
            if (dt > 1.0f) dt = 1.0f;
            last = now;
            fwm_update(&e->f, now, dt);
        }

        while (wl_display_prepare_read(wl.dpy) != 0) wl_display_dispatch_pending(wl.dpy);
        wl_display_flush(wl.dpy);
        struct pollfd pfd[2] = {{wl_display_get_fd(wl.dpy), POLLIN, 0}, {fwm_fd(&e->f), POLLIN, 0}};
        int timeout = 1000;
        if (wl.frame_ready) {
            double wait = next_frame - mono();
            timeout = wait <= 0 ? 0 : (int)(wait * 1000) + 1;
        }
        int pr = poll(pfd, pfd[1].fd >= 0 ? 2 : 1, timeout);
        if (pr > 0 && (pfd[0].revents & POLLIN)) {
            if (wl_display_read_events(wl.dpy) < 0) break;
        } else {
            wl_display_cancel_read(wl.dpy);
        }
        if (pfd[0].revents & (POLLERR | POLLHUP)) break;
        wl_display_dispatch_pending(wl.dpy);
        if (pr > 0 && pfd[1].fd >= 0 && (pfd[1].revents & (POLLIN | POLLHUP))) fwm_read(&e->f, mono());
    }
    unlink(pidfile);
    if (e->f.pid > 0) kill(e->f.pid, SIGTERM);
    wl_teardown(&wl);
    return 0;
}

/* ---------- control ---------- */

static int send_sig(int sig) {
    char path[512];
    runtime_path(path, sizeof path, "pid");
    FILE *f = fopen(path, "r");
    int pid = 0;
    if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
    if (pid <= 0 || kill(pid, sig) != 0) { fprintf(stderr, "mira: not running\n"); return 1; }
    return 0;
}

/* ---------- offline ---------- */

static void sim(Engine *e, float secs) {
    int frames = (int)(secs * 30);
    for (int i = 0; i < frames; i++) {
        engine_step(e, i / 30.0, 1.0f / 30);
        if (frames - i <= 90 || i % 2 == 0) engine_frame(e); /* feedback needs most frames */
    }
    engine_frame(e);
}

static int offline_init(Engine *e, Config *cfg, int w, int h, float scale) {
    e->cfg = *cfg;
    e->live = false;
    if (gfx_init_offscreen(&e->g) != 0) return -1;
    gfx_resize(&e->g, w, h, scale);
    fwm_fake(&e->f);
    snprintf(e->output, sizeof e->output, "%s", cfg->output);
    wall_sync(e, true);
    return 0;
}

static int run_shot(Config *cfg, uint64_t seed, float secs, const char *out, int w, int h) {
    Engine *e = calloc(1, sizeof *e);
    if (offline_init(e, cfg, w, h, cfg->scale) != 0) return 1;
    engine_seed(e, seed);
    if (load_scene(e, 0, seed, &e->info_cur, &e->seed_cur) != 0) return 1;
    sim(e, secs);
    uint8_t *px = malloc((size_t)w * h * 4);
    gfx_read(&e->g, px);
    png_write_rgba(out, px, w, h, 1);
    printf("0x%016llx  %s  -> %s\n", (unsigned long long)e->seed_cur, e->info_cur.desc, out);
    return 0;
}

static int run_sheet(Config *cfg, int n, uint64_t start, const char *out, float secs) {
    int cols = n <= 4 ? n : (n <= 9 ? 3 : 4);
    int rows = (n + cols - 1) / cols;
    int cw = 456, ch = 256, gap = 4;
    int W = cols * cw + (cols - 1) * gap, H = rows * ch + (rows - 1) * gap;
    uint8_t *sheet = calloc((size_t)W * H, 4);
    uint8_t *px = malloc((size_t)cw * ch * 4);
    rng_s = start;
    for (int i = 0; i < n; i++) {
        uint64_t seed = gen_make_seed(i == 0 ? start : rnd64(), cfg->wallpaper);
        uint64_t keep = rng_s;
        Engine *e = calloc(1, sizeof *e);
        if (offline_init(e, cfg, cw, ch, 1.0f) != 0) return 1;
        engine_seed(e, seed);
        if (load_scene(e, 0, seed, &e->info_cur, &e->seed_cur) != 0) { free(e); continue; }
        sim(e, secs);
        gfx_read(&e->g, px);
        int cx = (i % cols) * (cw + gap), cy = (i / cols) * (ch + gap);
        for (int y = 0; y < ch; y++)
            memcpy(sheet + ((size_t)(cy + y) * W + cx) * 4, px + (size_t)(ch - 1 - y) * cw * 4, (size_t)cw * 4);
        printf("%2d  0x%016llx  %s\n", i, (unsigned long long)e->seed_cur, e->info_cur.desc);
        eglMakeCurrent(e->g.dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(e->g.dpy, e->g.ctx);
        free(e);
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
    rng_s = start;
    int bad = 0;
    char err[8192];
    int fam_count[32] = {0};
    for (int i = 0; i < n; i++) {
        uint64_t seed = gen_make_seed(rnd64(), 0.5f);
        SceneInfo info;
        char *src = gen_scene(gen_make_seed(seed, cfg->wallpaper), &info);
        if (gfx_load(&e->g, 0, src, err, sizeof err) != 0) {
            bad++;
            printf("FAIL 0x%016llx  %s\n%s\n", (unsigned long long)seed, info.desc, err);
            if (bad <= 2) printf("----\n%s\n----\n", src);
        }
        (void)fam_count;
        free(src);
    }
    printf("%d/%d compiled\n", n - bad, n);
    return bad ? 1 : 0;
}

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);
    config_load(&cfg);
    const char *cmd = argc > 1 ? argv[1] : "run";

    if (!strcmp(cmd, "run")) return run_live(&cfg);
    if (!strcmp(cmd, "next")) return send_sig(SIGUSR1);
    if (!strcmp(cmd, "fav")) return send_sig(SIGUSR2);
    if (!strcmp(cmd, "show")) {
        if (argc < 3) { fprintf(stderr, "usage: mira show SEED\n"); return 2; }
        char path[512];
        runtime_path(path, sizeof path, "show");
        FILE *f = fopen(path, "w");
        if (f) { fprintf(f, "%s\n", argv[2]); fclose(f); }
        return send_sig(SIGUSR1);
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
            else seed = strtoull(argv[i], NULL, 0);
        }
        if (!seed) { rng_s = (uint64_t)time(NULL); seed = gen_make_seed(rnd64(), cfg.wallpaper); }
        return run_shot(&cfg, seed, secs, out, w, h);
    }
    if (!strcmp(cmd, "sheet")) {
        int n = argc > 2 ? atoi(argv[2]) : 12;
        uint64_t s = argc > 3 ? strtoull(argv[3], NULL, 0) : (uint64_t)time(NULL);
        const char *out = argc > 4 ? argv[4] : "mira-sheet.png";
        if (n < 1) n = 1;
        if (n > 32) n = 32;
        return run_sheet(&cfg, n, s, out, 6);
    }
    if (!strcmp(cmd, "check")) {
        int n = argc > 2 ? atoi(argv[2]) : 200;
        uint64_t s = argc > 3 ? strtoull(argv[3], NULL, 0) : 1;
        return run_check(&cfg, n, s);
    }
    fprintf(stderr, "usage: mira [run|next|show SEED|fav|shot|sheet|check]\n");
    return 2;
}
