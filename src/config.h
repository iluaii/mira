#ifndef MIRA_CONFIG_H
#define MIRA_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define MAX_KINDS 64

typedef struct {
    /* [general] */
    char output[64];
    char mirror[64];
    float fps, scale, opacity, speed;
    /* [scenes] */
    float idle, duration, transition;
    float w_abstract, w_wallpaper, w_simulation, w_space, w_labyrinth;
    float visitors;
    float favorites;
    uint64_t seed;
    /* [families] — per-kind weight, indexed like gen_kind_name() */
    float family[MAX_KINDS];
    /* [react] — what drives what; 0 switches a link off */
    float r_windows, r_window_events, r_focus, r_desktops;
    float r_audio_energy, r_audio_bass, r_audio_treble, r_beat;
    float r_ambient_color, r_ambient_wallpaper, r_cursor, r_theme;
    /* [audio] */
    bool audio;
    char audio_source[128];
    float audio_gain;
    /* [ambient] */
    bool ambient;
    bool ambient_picture;
    float ambient_fps;
    /* [wallpaper] */
    char wallpaper_path[512];
    /* [time] */
    bool time;
    float night_start, night_end, night_brightness, night_speed;
    /* [taste] */
    bool taste;
    float taste_learn, taste_breed;
    /* [sim] */
    float physarum_agents, rd_steps, fluid_res;
    /* [music] */
    bool music;
    float music_palette;
    /* [weather] */
    char weather_mode[16];
    float weather_amount, weather_wind;
    bool weather_piles, weather_season, weather_online;
    char weather_lat[32], weather_lon[32];
    /* [guard] */
    bool guard;
    float guard_budget, guard_min_scale;
    bool guard_yield;
    float guard_yield_busy, guard_yield_fps;
    /* [scenes] cont. */
    float busy_duration;
} Config;

void config_defaults(Config *c);
/* Reads the config file over the defaults. Returns its mtime (0 if absent). */
long long config_load(Config *c);
const char *config_path(void);
/* mtime of the config file now, 0 if absent */
long long config_mtime(void);
/* Writes the fully commented default config to path. */
int config_write_template(const char *path);
/* Sets section.key = val (val written as is: quote strings yourself) in the
 * config file, keeping everything else. */
int config_set(const char *section, const char *key, const char *val);

#endif
