/*
 * Talks to fwm through fwmctl: one long-lived `fwmctl subscribe` for events,
 * and short `fwmctl state` / `windows` / `theme` calls when something changed.
 * Without fwm nothing here fails; mira just runs on its own clock.
 */
#define _GNU_SOURCE
#include "fwm.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---------- tiny JSON scanning ---------- */

static const char *ws(const char *p, const char *e) {
    while (p < e && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r' || *p == ',')) p++;
    return p;
}

static const char *skip_str(const char *p, const char *e) {
    p++;
    while (p < e && *p != '"') { if (*p == '\\') p++; p++; }
    return p < e ? p + 1 : e;
}

/* p at '{' or '['; returns one past the matching close */
static const char *skip_block(const char *p, const char *e) {
    int depth = 0;
    while (p < e) {
        if (*p == '"') { p = skip_str(p, e); continue; }
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
        p++;
    }
    return e;
}

/* value of key at the top level of the object [b,e) */
static const char *find_key(const char *b, const char *e, const char *key) {
    size_t kl = strlen(key);
    const char *p = b + 1;
    while (p < e) {
        p = ws(p, e);
        if (p >= e || *p == '}') return NULL;
        if (*p != '"') return NULL;
        const char *ks = p + 1;
        const char *ke = skip_str(p, e);
        bool match = (size_t)(ke - 1 - ks) == kl && !memcmp(ks, key, kl);
        p = ws(ke, e);
        if (p < e && *p == ':') p++;
        p = ws(p, e);
        if (match) return p;
        /* skip the value */
        if (*p == '"') p = skip_str(p, e);
        else if (*p == '{' || *p == '[') p = skip_block(p, e);
        else while (p < e && *p != ',' && *p != '}') p++;
    }
    return NULL;
}

static bool get_num(const char *b, const char *e, const char *key, double *out) {
    const char *v = find_key(b, e, key);
    if (!v || *v == 'n') return false;
    if (*v == 't') { *out = 1; return true; }
    if (*v == 'f') { *out = 0; return true; }
    *out = strtod(v, NULL);
    return true;
}

static bool get_str(const char *b, const char *e, const char *key, char *out, size_t n) {
    const char *v = find_key(b, e, key);
    if (!v || *v != '"') return false;
    const char *end = skip_str(v, e) - 1;
    size_t len = end - (v + 1);
    if (len >= n) len = n - 1;
    memcpy(out, v + 1, len);
    out[len] = 0;
    return true;
}

/* ---------- running fwmctl ---------- */

static char *run(const char *cmd, size_t *len) {
    FILE *p = popen(cmd, "r");
    if (!p) return NULL;
    size_t cap = 8192, n = 0;
    char *s = malloc(cap);
    size_t k;
    while ((k = fread(s + n, 1, cap - n - 1, p)) > 0) {
        n += k;
        if (cap - n < 1024) { cap *= 2; s = realloc(s, cap); }
    }
    s[n] = 0;
    int rc = pclose(p);
    if (rc != 0 || n == 0) { free(s); return NULL; }
    if (len) *len = n;
    return s;
}

static float hue_of(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (h % 1000) / 1000.0f;
}

static void hex(const char *s, float out[3]) {
    if (*s == '#') s++;
    unsigned v = (unsigned)strtoul(s, NULL, 16);
    out[0] = ((v >> 16) & 255) / 255.0f;
    out[1] = ((v >> 8) & 255) / 255.0f;
    out[2] = (v & 255) / 255.0f;
}

static void load_theme(Fwm *f) {
    size_t n;
    char *s = run("fwmctl theme 2>/dev/null", &n);
    if (!s) return;
    const char *e = s + n;
    const char *c = find_key(s, e, "colors");
    if (c && *c == '{') {
        const char *ce = skip_block(c, e);
        const char *keys[4] = {"pill", "border_inactive", "accent", "text"};
        for (int i = 0; i < 4; i++) {
            char v[16];
            if (get_str(c, ce, keys[i], v, sizeof v)) hex(v, f->tpal[i]);
        }
        for (int j = 0; j < 3; j++) f->tpal[0][j] *= 0.6f;
    }
    free(s);
}

static Track *track(Fwm *f, int id) {
    for (int i = 0; i < f->ntr; i++) if (f->tr[i].id == id) return &f->tr[i];
    return NULL;
}

static void refresh(Fwm *f) {
    size_t n;
    char *s = run("fwmctl state 2>/dev/null", &n);
    if (!s) return;
    const char *e = s + n;
    double cam = 0, W = 1920, H = 1080, own_x = 0, mir_x = -1;
    int desk = -1;
    const char *outs = find_key(s, e, "outputs");
    if (outs && *outs == '[') {
        const char *oe = skip_block(outs, e);
        const char *p = outs + 1;
        while (p < oe) {
            p = ws(p, oe);
            if (*p != '{') break;
            const char *be = skip_block(p, oe);
            char name[64] = "";
            get_str(p, be, "name", name, sizeof name);
            bool want = f->mirror[0] ? !strcmp(name, f->mirror) : strcmp(name, f->output) != 0;
            double ox = 0;
            get_num(p, be, "x", &ox);
            if (!strcmp(name, f->output)) own_x = ox;
            if (want && desk < 0) {
                mir_x = ox;
                double d = -1;
                get_num(p, be, "desktop", &d);
                get_num(p, be, "camera_x", &cam);
                get_num(p, be, "width", &W);
                get_num(p, be, "height", &H);
                desk = (int)d;
            }
            p = be;
        }
    }
    if (desk < 0) { double d = 0; get_num(s, e, "desktop", &d); desk = (int)d; }
    if (mir_x >= 0) f->side = mir_x < own_x ? -1.0f : 1.0f;
    /* modes array: is the mirrored desktop physics? */
    f->physics = false;
    const char *modes = find_key(s, e, "modes");
    if (modes && *modes == '[') {
        const char *me = skip_block(modes, e);
        const char *p = modes + 1;
        for (int i = 0; p < me; i++) {
            p = ws(p, me);
            if (*p != '"') break;
            const char *q = skip_str(p, me);
            if (i == desk && !strncmp(p, "\"physics\"", 9)) f->physics = true;
            p = q;
        }
    }
    free(s);

    if (f->desktop >= 0 && desk != f->desktop) f->desktop_changed = true;
    f->desktop = desk;
    if (W < 1) W = 1;
    if (H < 1) H = 1;

    s = run("fwmctl windows 2>/dev/null", &n);
    if (!s) return;
    e = s + n;
    for (int i = 0; i < f->ntr; i++) f->tr[i].seen = false;
    const char *arr = find_key(s, e, "windows");
    if (arr && *arr == '[') {
        const char *ae = skip_block(arr, e);
        const char *p = arr + 1;
        while (p < ae) {
            p = ws(p, ae);
            if (*p != '{') break;
            const char *be = skip_block(p, ae);
            double id = 0, x = 0, y = 0, w = 0, h = 0, d = -1, foc = 0;
            char app[128] = "";
            get_num(p, be, "id", &id);
            get_num(p, be, "x", &x);
            get_num(p, be, "y", &y);
            get_num(p, be, "width", &w);
            get_num(p, be, "height", &h);
            get_num(p, be, "desktop", &d);
            get_num(p, be, "focused", &foc);
            get_str(p, be, "app_id", app, sizeof app);
            p = be;
            if ((int)d != desk || w < 2 || h < 2) continue;
            Track *t = track(f, (int)id);
            if (!t) {
                if (f->ntr >= 32) continue;
                t = &f->tr[f->ntr++];
                memset(t, 0, sizeof *t);
                t->id = (int)id;
                t->pulse = 1;
                t->x = (float)((x - cam) / W); t->y = (float)(y / H);
                t->w = (float)(w / W); t->h = (float)(h / H);
            }
            t->tx = (float)((x - cam) / W); t->ty = (float)(y / H);
            t->tw = (float)(w / W); t->th = (float)(h / H);
            t->tfocus = foc > 0.5 ? 1 : 0;
            t->hue = hue_of(app[0] ? app : "?");
            t->alive = t->seen = true;
        }
    }
    for (int i = 0; i < f->ntr; i++) if (!f->tr[i].seen) f->tr[i].alive = false;
    free(s);
}

/* ---------- subscription ---------- */

static void start_sub(Fwm *f) {
    int pfd[2];
    if (pipe(pfd) < 0) return;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return; }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        dup2(pfd[1], 1);
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) dup2(nul, 2);
        close(pfd[0]);
        close(pfd[1]);
        execlp("fwmctl", "fwmctl", "subscribe", (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
    f->fd = pfd[0];
    f->pid = pid;
    f->blen = 0;
}

static void stop_sub(Fwm *f, double now) {
    if (f->fd >= 0) close(f->fd);
    if (f->pid > 0) { kill(f->pid, SIGTERM); waitpid(f->pid, NULL, 0); }
    f->fd = -1;
    f->pid = 0;
    f->next_retry = now + 5;
}

static void on_event(Fwm *f, const char *b, const char *e, double now) {
    char ev[32] = "";
    if (!get_str(b, e, "event", ev, sizeof ev)) return;
    double id = -1;
    get_num(b, e, "id", &id);
    Track *t = id >= 0 ? track(f, (int)id) : NULL;
    bool activity = true;
    if (!strcmp(ev, "window_open")) { f->energy += 0.6f; f->kick = true; f->dirty = true; }
    else if (!strcmp(ev, "window_close")) { f->energy += 0.45f; f->kick = true; f->dirty = true; }
    else if (!strcmp(ev, "window_focus")) { f->energy += 0.15f; f->dirty = true; if (t) t->pulse = fminf(t->pulse + 0.5f, 1.5f); }
    else if (!strcmp(ev, "window_title")) {
        /* terminals spin their titles on their own; that is life, not presence */
        activity = false;
        f->energy += 0.02f;
        if (t) t->pulse = fminf(t->pulse + 0.12f, 1.0f);
    }
    else if (!strcmp(ev, "desktop")) { f->energy += 0.3f; f->dirty = true; }
    else if (!strcmp(ev, "mode")) { f->energy += 0.3f; f->dirty = true; }
    else if (!strcmp(ev, "gravity")) { f->energy += 0.3f; }
    else if (!strcmp(ev, "palette")) { load_theme(f); }
    else if (!strcmp(ev, "ui")) { f->energy += 0.1f; }
    else activity = false;
    if (activity) f->last_event = now;
    if (f->energy > 2.0f) f->energy = 2.0f;
}

void fwm_init(Fwm *f, const char *output, const char *mirror, double now) {
    memset(f, 0, sizeof *f);
    snprintf(f->output, sizeof f->output, "%s", output ? output : "");
    snprintf(f->mirror, sizeof f->mirror, "%s", mirror ? mirror : "");
    f->fd = -1;
    f->desktop = -1;
    f->side = -1;
    f->last_event = now;
    /* neutral dusk palette until fwm answers */
    float def[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
    memcpy(f->pal, def, sizeof def);
    memcpy(f->tpal, def, sizeof def);
    load_theme(f);
    memcpy(f->pal, f->tpal, sizeof f->pal);
    refresh(f);
    f->desktop_changed = false;
    start_sub(f);
}

int fwm_fd(Fwm *f) { return f->fd; }

void fwm_read(Fwm *f, double now) {
    for (;;) {
        ssize_t k = read(f->fd, f->buf + f->blen, sizeof f->buf - 1 - f->blen);
        if (k < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if (k <= 0) { stop_sub(f, now); return; }
        f->blen += (int)k;
        f->buf[f->blen] = 0;
        char *line = f->buf, *nl;
        while ((nl = strchr(line, '\n'))) {
            *nl = 0;
            if (line[0] == '{' && strstr(line, "\"event\"")) on_event(f, line, nl, now);
            line = nl + 1;
        }
        int rest = f->blen - (int)(line - f->buf);
        memmove(f->buf, line, rest);
        f->blen = rest;
        if (f->blen >= (int)sizeof f->buf - 1) f->blen = 0; /* absurd line: drop */
    }
}

void fwm_update(Fwm *f, double now, float dt) {
    if (f->fd < 0 && now >= f->next_retry && f->next_retry > 0) start_sub(f);
    if (now >= f->next_poll) { f->dirty = true; }
    if (f->dirty) {
        refresh(f);
        f->dirty = false;
        f->next_poll = now + (f->physics ? 0.2 : 2.0);
    }
    float k = 1 - expf(-dt * 5);
    for (int i = 0; i < f->ntr; i++) {
        Track *t = &f->tr[i];
        t->x += (t->tx - t->x) * k; t->y += (t->ty - t->y) * k;
        t->w += (t->tw - t->w) * k; t->h += (t->th - t->h) * k;
        float target = t->alive ? 1.0f : 0.0f;
        float rate = t->alive ? 1.2f : 0.8f;
        t->strength += (target - t->strength) * (1 - expf(-dt * rate));
        t->focus += (t->tfocus - t->focus) * (1 - expf(-dt * 3));
        t->pulse *= expf(-dt * 1.2f);
    }
    for (int i = 0; i < f->ntr;) {
        if (!f->tr[i].alive && f->tr[i].strength < 0.01f) f->tr[i] = f->tr[--f->ntr];
        else i++;
    }
    f->energy *= expf(-dt * 0.45f);
    float pk = 1 - expf(-dt * 0.8f);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) f->pal[i][j] += (f->tpal[i][j] - f->pal[i][j]) * pk;
}

int fwm_pack(Fwm *f, float win[MAX_WIN][4], float wini[MAX_WIN][4]) {
    int idx[32], n = f->ntr;
    for (int i = 0; i < n; i++) idx[i] = i;
    /* biggest and most present first */
    for (int i = 1; i < n; i++) {
        int v = idx[i], j = i;
        float sv = f->tr[v].w * f->tr[v].h * f->tr[v].strength;
        while (j > 0 && f->tr[idx[j - 1]].w * f->tr[idx[j - 1]].h * f->tr[idx[j - 1]].strength < sv) { idx[j] = idx[j - 1]; j--; }
        idx[j] = v;
    }
    if (n > MAX_WIN) n = MAX_WIN;
    for (int i = 0; i < n; i++) {
        Track *t = &f->tr[idx[i]];
        win[i][0] = t->x; win[i][1] = t->y; win[i][2] = t->w; win[i][3] = t->h;
        wini[i][0] = t->strength; wini[i][1] = t->focus; wini[i][2] = t->hue; wini[i][3] = t->pulse;
    }
    return n;
}

void fwm_fake(Fwm *f) {
    memset(f, 0, sizeof *f);
    f->fd = -1;
    f->side = -1;
    float def[4][3] = {{.05f, .04f, .07f}, {.30f, .22f, .35f}, {.93f, .55f, .30f}, {.95f, .93f, .90f}};
    memcpy(f->pal, def, sizeof def);
    memcpy(f->tpal, def, sizeof def);
    float r[3][4] = {{.03f, .05f, .55f, .9f}, {.6f, .05f, .37f, .45f}, {.6f, .52f, .37f, .43f}};
    for (int i = 0; i < 3; i++) {
        Track *t = &f->tr[f->ntr++];
        t->id = i + 1;
        t->x = t->tx = r[i][0]; t->y = t->ty = r[i][1]; t->w = t->tw = r[i][2]; t->h = t->th = r[i][3];
        t->strength = 1; t->alive = true;
        t->focus = t->tfocus = i == 0;
        t->hue = 0.2f + 0.3f * i;
    }
    load_theme(f);
    memcpy(f->pal, f->tpal, sizeof f->pal);
}
