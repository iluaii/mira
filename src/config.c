/*
 * The config is one table: every option has a section, a key, a default and a
 * line saying what it changes. The parser, the defaults and the commented
 * template (`mira config`) are all read off that table, so they cannot drift.
 */
#define _GNU_SOURCE
#include "config.h"
#include "gen.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { T_F, T_B, T_S, T_U64 };

typedef struct {
    const char *section, *key;
    int type;
    size_t off, size;
    const char *def;
    const char *doc;
} Opt;

#define F(sec, k, field, d, doc) {sec, k, T_F, offsetof(Config, field), 0, d, doc}
#define B(sec, k, field, d, doc) {sec, k, T_B, offsetof(Config, field), 0, d, doc}
#define S(sec, k, field, d, doc) {sec, k, T_S, offsetof(Config, field), sizeof(((Config *)0)->field), d, doc}

static const Opt opts[] = {
    S("general", "output", output, "", "monitor mira lives on (see `mira outputs`); empty = the smallest"),
    S("general", "mirror", mirror, "", "monitor whose windows, picture and life drive mira; empty = any other"),
    F("general", "fps", fps, "30", "frame cap"),
    F("general", "scale", scale, "2.0", "render resolution vs the monitor; 2 = supersampled and crisp, 1 = native, lower = cheaper"),
    F("general", "opacity", opacity, "1.0", "below 1 the real wallpaper shows through mira"),
    F("general", "speed", speed, "1.0", "how fast everything moves"),

    F("scenes", "idle", idle, "60", "seconds without desktop events before scenes start rotating on their own"),
    F("scenes", "duration", duration, "150", "seconds a scene lasts once you are idle"),
    F("scenes", "busy_duration", busy_duration, "300", "seconds a scene lasts while you use the computer; 0 = change only when idle"),
    F("scenes", "transition", transition, "12", "seconds a crossfade takes"),
    F("scenes", "abstract", w_abstract, "1.0", "weight of abstract shader scenes (fractals, tunnels, ribbons...)"),
    F("scenes", "wallpaper", w_wallpaper, "1.0", "weight of scenes built on the wallpaper (ice, glass, black hole...)"),
    F("scenes", "simulation", w_simulation, "0.7", "weight of live simulations (slime mould, reaction-diffusion, fluid)"),
    F("scenes", "space", w_space, "0.8", "weight of space scenes (nebulae, galaxies, the star Mira, the sun, aurora, colliding galaxies)"),
    F("scenes", "labyrinth", w_labyrinth, "0.6", "weight of labyrinth scenes (paper cut-out collage worlds: collage, rose garden, sweets, corridor of doors)"),
    F("scenes", "visitors", visitors, "300", "paper cut-outs from the labyrinth wander over other scenes about once in this many seconds; 0 = never (mira off visitors)"),
    F("scenes", "favorites", favorites, "0.25", "chance a rotation shows one of your favourites (`mira fav`)"),
    {"scenes", "seed", T_U64, offsetof(Config, seed), 0, "0", "first scene; 0 = random"},

    F("react", "windows", r_windows, "1.0", "how hard windows of the mirrored monitor bend the picture where they stand"),
    F("react", "window_events", r_window_events, "1.0", "opening/closing windows jolts the scene's numbers and adds energy"),
    F("react", "focus", r_focus, "1.0", "the focused window pulls harder and pulses"),
    F("react", "desktops", r_desktops, "1.0", "switching desktops crossfades to that desktop's world of the day (0 = off)"),
    F("react", "audio_energy", r_audio_energy, "1.0", "loudness speeds the scene up and brightens it"),
    F("react", "audio_bass", r_audio_bass, "1.0", "bass kicks the zoom, cracks the ice, pushes the fluid"),
    F("react", "audio_treble", r_audio_treble, "1.0", "treble makes things sparkle"),
    F("react", "beat", r_beat, "1.0", "detected beats fire bursts: splats, flashes, drops in the reaction"),
    F("react", "ambient_color", r_ambient_color, "0.25", "the colours of the mirrored monitor tint every scene (ambilight)"),
    F("react", "ambient_wallpaper", r_ambient_wallpaper, "1.0", "while the mirrored monitor moves (a film), wallpaper scenes use its picture instead"),
    F("react", "cursor", r_cursor, "0.0", "the pointer on mira's monitor stirs the picture; a click is a burst (0 = clicks pass through)"),
    F("react", "theme", r_theme, "1.0", "how far colours lean towards fwm's wallpaper palette"),

    B("audio", "enabled", audio, "true", "listen to what the computer plays"),
    S("audio", "source", audio_source, "@DEFAULT_MONITOR@", "PulseAudio/PipeWire source; the default is whatever you hear"),
    F("audio", "gain", audio_gain, "1.0", "sensitivity"),

    B("ambient", "enabled", ambient, "true", "watch the mirrored monitor (needed for ambient_color / ambient_wallpaper)"),
    B("ambient", "picture", ambient_picture, "false", "let the mirrored monitor's picture itself appear here (film bending, spill); false = only its colour"),
    F("ambient", "fps", ambient_fps, "8", "captures per second; lower is cheaper for fwm"),

    S("wallpaper", "path", wallpaper_path, "", "image to use; empty = what fwm shows on `output`"),

    B("time", "enabled", time, "true", "calmer and darker at night"),
    F("time", "night_start", night_start, "23", "hour the night begins"),
    F("time", "night_end", night_end, "7", "hour it ends"),
    F("time", "night_brightness", night_brightness, "0.7", "brightness at night"),
    F("time", "night_speed", night_speed, "0.6", "speed at night"),

    B("taste", "enabled", taste, "true", "learn what you like: `mira fav` is a like, `mira next` early on is a skip"),
    F("taste", "learn", taste_learn, "1.0", "how fast likes and skips shift the odds"),
    F("taste", "breed", taste_breed, "0.2", "chance a rotation breeds two favourites into a new scene"),

    F("sim", "physarum_agents", physarum_agents, "400000", "slime mould agents"),
    F("sim", "rd_steps", rd_steps, "8", "reaction-diffusion steps per frame (faster growth, more GPU)"),
    F("sim", "fluid_res", fluid_res, "256", "fluid grid width"),

    B("music", "enabled", music, "true", "while something plays, take colours from its cover art (any MPRIS player: Firefox, mpv, Spotify...)"),
    F("music", "palette", music_palette, "0.7", "how strongly the cover's colours recolour the shader scenes"),

    S("weather", "mode", weather_mode, "auto", "auto = real weather if online, else snow in winter; or snow / rain / storm / off"),
    F("weather", "amount", weather_amount, "1.0", "how much snow or rain"),
    F("weather", "wind", weather_wind, "0.15", "sideways drift for snow you set by hand, -1..1 (real weather brings its own)"),
    B("weather", "piles", weather_piles, "true", "snow settles on the tops of the other monitor's windows and on the bottom edge"),
    B("weather", "season", weather_season, "true", "in auto mode without online weather: snow in December, January and February"),
    B("weather", "online", weather_online, "false", "fetch the real weather every 15 min from open-meteo.com (sends latitude/longitude there)"),
    S("weather", "latitude", weather_lat, "", "your latitude for online weather, e.g. \"52.52\""),
    S("weather", "longitude", weather_lon, "", "your longitude for online weather, e.g. \"13.40\""),

    B("guard", "enabled", guard, "true", "lag guard: mira watches its own GPU time and lowers quality instead of stuttering"),
    F("guard", "budget_ms", guard_budget, "10", "GPU milliseconds per frame mira may use; above it the render scale drops, then the fps"),
    F("guard", "min_scale", guard_min_scale, "1.0", "the guard never renders below this scale"),
    B("guard", "yield", guard_yield, "true", "when something else loads the GPU (a game), mira slows down to leave it room"),
    F("guard", "yield_busy", guard_yield_busy, "70", "GPU load from other programs, in %, at which mira yields"),
    F("guard", "yield_fps", guard_yield_fps, "8", "frame rate while yielding"),
};
#define NOPTS (sizeof opts / sizeof opts[0])

/* numbers also take true/false, so a weight doubles as a switch */
static float num(const char *v) {
    if (!strcmp(v, "true") || !strcmp(v, "on")) return 1;
    if (!strcmp(v, "false") || !strcmp(v, "off")) return 0;
    return strtof(v, NULL);
}

static void set(Config *c, const Opt *o, const char *v) {
    char *p = (char *)c + o->off;
    switch (o->type) {
    case T_F: *(float *)p = num(v); break;
    case T_B: *(bool *)p = !strcmp(v, "true") || !strcmp(v, "1"); break;
    case T_U64: *(uint64_t *)p = strtoull(v, NULL, 0); break;
    case T_S: snprintf(p, o->size, "%s", v); break;
    }
}

void config_defaults(Config *c) {
    memset(c, 0, sizeof *c);
    for (size_t i = 0; i < NOPTS; i++) set(c, &opts[i], opts[i].def);
    for (int i = 0; i < MAX_KINDS; i++) c->family[i] = 1.0f;
}

const char *config_path(void) {
    static char path[512];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(path, sizeof path, "%s/mira/config.toml", xdg);
    else snprintf(path, sizeof path, "%s/.config/mira/config.toml", home ? home : ".");
    return path;
}

long long config_mtime(void) {
    struct stat st;
    return stat(config_path(), &st) == 0 ? (long long)st.st_mtime * 1000 + st.st_mtim.tv_nsec / 1000000 : 0;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* strips quotes, or a trailing comment from a bare value */
static char *value(char *v) {
    if (*v == '"' || *v == '\'') {
        char q = *v++;
        char *e = strchr(v, q);
        if (e) *e = 0;
        return v;
    }
    char *h = strchr(v, '#');
    if (h) *h = 0;
    return trim(v);
}

static void clamp(float *v, float lo, float hi) { if (*v < lo) *v = lo; if (*v > hi) *v = hi; }

long long config_load(Config *c) {
    const char *path = config_path();
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[1024], section[64] = "";
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        char *s = trim(line);
        if (!*s || *s == '#') continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (e) { *e = 0; snprintf(section, sizeof section, "%s", trim(s + 1)); }
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) { fprintf(stderr, "mira: %s:%d: expected key = value\n", path, n); continue; }
        *eq = 0;
        char *k = trim(s), *v = value(trim(eq + 1));
        bool found = false;
        if (!strcmp(section, "families")) {
            for (int i = 0; i < gen_kind_count(); i++)
                if (!strcmp(gen_kind_name(i), k)) { c->family[i] = num(v); found = true; }
        } else {
            for (size_t i = 0; i < NOPTS; i++) {
                /* keys of the old flat format still work when there is no section */
                if (strcmp(opts[i].key, k) || (section[0] && strcmp(opts[i].section, section))) continue;
                set(c, &opts[i], v);
                found = true;
                break;
            }
        }
        if (!found) fprintf(stderr, "mira: %s:%d: unknown key '%s'%s%s\n", path, n, k, section[0] ? " in " : "", section);
    }
    fclose(f);
    clamp(&c->fps, 1, 240);
    clamp(&c->scale, 0.1f, 3);
    clamp(&c->opacity, 0, 1);
    if (c->transition < 0.5f) c->transition = 0.5f;
    clamp(&c->ambient_fps, 0.5f, 60);
    clamp(&c->physarum_agents, 1000, 4000000);
    clamp(&c->rd_steps, 1, 64);
    clamp(&c->guard_budget, 1, 100);
    clamp(&c->guard_min_scale, 0.25f, 4);
    clamp(&c->guard_yield_fps, 1, 240);
    clamp(&c->fluid_res, 64, 1024);
    return config_mtime();
}

int config_set(const char *section, const char *key, const char *val) {
    const char *path = config_path();
    FILE *f = fopen(path, "r");
    if (!f) {
        if (config_write_template(path) != 0) return -1;
        f = fopen(path, "r");
        if (!f) return -1;
    }
    char *out = NULL;
    size_t on = 0;
    FILE *o = open_memstream(&out, &on);
    char line[1024], sec[64] = "";
    bool done = false, seen_sec = false;
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '[') {
            if (!done && !strcmp(sec, section)) {
                /* section ends without the key: add it at its end */
                fprintf(o, "%s = %s\n\n", key, val);
                done = true;
            }
            char *e = strchr(s, ']');
            snprintf(sec, sizeof sec, "%.*s", e ? (int)(e - s - 1) : 0, s + 1);
            if (!strcmp(sec, section)) seen_sec = true;
        }
        if (!done && !strcmp(sec, section) && !strncmp(s, key, kl) &&
            (s[kl] == ' ' || s[kl] == '=' || s[kl] == '\t')) {
            fprintf(o, "%s = %s\n", key, val);
            done = true;
            continue;
        }
        fputs(line, o);
    }
    if (!done) {
        if (!seen_sec) fprintf(o, "\n[%s]\n", section);
        fprintf(o, "%s = %s\n", key, val);
    }
    fclose(f);
    fclose(o);
    f = fopen(path, "w");
    if (!f) { free(out); return -1; }
    fwrite(out, 1, on, f);
    fclose(f);
    free(out);
    return 0;
}

int config_write_template(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# mira — living wallpaper for the second monitor.\n"
               "# Saved changes apply within a couple of seconds; no restart needed\n"
               "# (output, mirror, scale and opacity restart mira on its own).\n");
    const char *sec = "";
    for (size_t i = 0; i < NOPTS; i++) {
        if (strcmp(sec, opts[i].section)) {
            sec = opts[i].section;
            fprintf(f, "\n[%s]\n", sec);
            if (!strcmp(sec, "react"))
                fprintf(f, "# What drives what. Each is a strength: 0 switches the link off, 1 is normal, 2 is double.\n");
        }
        fprintf(f, "# %s\n", opts[i].doc);
        if (opts[i].type == T_S) fprintf(f, "%s = \"%s\"\n", opts[i].key, opts[i].def);
        else fprintf(f, "%s = %s\n", opts[i].key, opts[i].def);
        if (!strcmp(opts[i].section, "scenes") && !strcmp(opts[i].key, "seed")) {
            fprintf(f, "\n[families]\n# Switches for every kind of scene: false = never shown.\n"
                       "# A number works too: 0.5 = half as often, 2 = twice as often.\n"
                       "# From the shell: mira off ice planet / mira on ice\n");
            int cat = -1;
            for (int k = 0; k < gen_kind_count(); k++) {
                if (gen_kind_cat(k) != cat) {
                    cat = gen_kind_cat(k);
                    fprintf(f, "# %s\n", cat == 0 ? "abstract" : cat == 1 ? "on the wallpaper" : cat == 2 ? "simulations" : cat == 3 ? "space" : "labyrinth");
                }
                fprintf(f, "%s = true\n", gen_kind_name(k));
            }
        }
    }
    fclose(f);
    return 0;
}
