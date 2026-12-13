#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_defaults(Config *c) {
    memset(c, 0, sizeof *c);
    c->fps = 30;
    c->scale = 2.0f;
    c->opacity = 1.0f;
    c->idle = 60;
    c->scene = 150;
    c->transition = 12;
    c->speed = 1.0f;
    c->theme = 1.0f;
    c->favorites = 0.25f;
    c->wallpaper = 0.5f;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static void set_str(char *dst, size_t n, const char *v) {
    if (*v == '"' || *v == '\'') {
        char q = *v++;
        const char *e = strchr(v, q);
        size_t len = e ? (size_t)(e - v) : strlen(v);
        if (len >= n) len = n - 1;
        memcpy(dst, v, len);
        dst[len] = 0;
    } else {
        snprintf(dst, n, "%s", v);
    }
}

void config_load(Config *c) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[512];
    if (xdg && *xdg) snprintf(path, sizeof path, "%s/mira/config.toml", xdg);
    else snprintf(path, sizeof path, "%s/.config/mira/config.toml", home ? home : ".");
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        char *s = trim(line);
        if (!*s || *s == '#' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) { fprintf(stderr, "mira: %s:%d: expected key = value\n", path, n); continue; }
        *eq = 0;
        char *k = trim(s), *v = trim(eq + 1);
        /* strip a trailing comment outside quotes */
        if (*v != '"' && *v != '\'') { char *h = strchr(v, '#'); if (h) { *h = 0; v = trim(v); } }
        if (!strcmp(k, "output")) set_str(c->output, sizeof c->output, v);
        else if (!strcmp(k, "mirror")) set_str(c->mirror, sizeof c->mirror, v);
        else if (!strcmp(k, "fps")) c->fps = strtof(v, NULL);
        else if (!strcmp(k, "scale")) c->scale = strtof(v, NULL);
        else if (!strcmp(k, "opacity")) c->opacity = strtof(v, NULL);
        else if (!strcmp(k, "idle")) c->idle = strtof(v, NULL);
        else if (!strcmp(k, "scene")) c->scene = strtof(v, NULL);
        else if (!strcmp(k, "transition")) c->transition = strtof(v, NULL);
        else if (!strcmp(k, "speed")) c->speed = strtof(v, NULL);
        else if (!strcmp(k, "theme")) c->theme = strtof(v, NULL);
        else if (!strcmp(k, "favorites")) c->favorites = strtof(v, NULL);
        else if (!strcmp(k, "wallpaper")) c->wallpaper = strtof(v, NULL);
        else if (!strcmp(k, "wallpaper_path")) set_str(c->wallpaper_path, sizeof c->wallpaper_path, v);
        else if (!strcmp(k, "seed")) {
            char tmp[64]; set_str(tmp, sizeof tmp, v);
            c->seed = strtoull(tmp, NULL, 0);
        } else fprintf(stderr, "mira: %s:%d: unknown key '%s'\n", path, n, k);
    }
    fclose(f);
    if (c->fps < 1) c->fps = 1;
    if (c->fps > 240) c->fps = 240;
    if (c->scale < 0.1f) c->scale = 0.1f;
    if (c->scale > 3) c->scale = 3;
    if (c->opacity < 0) c->opacity = 0;
    if (c->opacity > 1) c->opacity = 1;
    if (c->transition < 0.5f) c->transition = 0.5f;
}
