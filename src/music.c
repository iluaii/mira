/*
 * The colours of what is playing: asks the MPRIS players on the session bus
 * (through dbus-send/gdbus, every few seconds, in a thread) for the cover of
 * the track that is playing, and turns it into a four-colour palette.
 * Nothing about the track leaves the machine; a cover given as an http(s) URL
 * is downloaded from where the player says it is.
 */
#define _GNU_SOURCE
#include "music.h"
#include "wall.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t th;
static bool running;
static volatile bool quit;
static MusicState st;

static int run(const char *cmd, char *out, size_t n) {
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    size_t k = fread(out, 1, n - 1, p);
    out[k] = 0;
    return pclose(p);
}

static void url_decode(char *s) {
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && s[1] && s[2]) {
            char h[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(h, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

static void palette(const uint8_t *px, int n, float pal[4][3]) {
    /* sort indices by luma (insertion sort is fine for 48x48) */
    int *idx = malloc(sizeof(int) * n);
    float *lu = malloc(sizeof(float) * n);
    for (int i = 0; i < n; i++) {
        idx[i] = i;
        lu[i] = (0.299f * px[i * 4] + 0.587f * px[i * 4 + 1] + 0.114f * px[i * 4 + 2]) / 255.0f;
    }
    for (int i = 1; i < n; i++) {
        int v = idx[i], j = i - 1;
        while (j >= 0 && lu[idx[j]] > lu[v]) { idx[j + 1] = idx[j]; j--; }
        idx[j + 1] = v;
    }
    int ranges[3][2] = {{0, n * 15 / 100}, {n * 40 / 100, n * 60 / 100}, {n * 85 / 100, n}};
    int slot[3] = {0, 1, 3};
    for (int r = 0; r < 3; r++) {
        float acc[3] = {0, 0, 0};
        int cnt = 0;
        for (int i = ranges[r][0]; i < ranges[r][1]; i++, cnt++)
            for (int c = 0; c < 3; c++) acc[c] += px[idx[i] * 4 + c] / 255.0f;
        for (int c = 0; c < 3; c++) pal[slot[r]][c] = cnt ? acc[c] / cnt : 0.5f;
    }
    /* accent: the most colourful pixels */
    float best[3] = {0.9f, 0.5f, 0.3f}, bs = -1;
    float acc[3] = {0, 0, 0}, wsum = 0;
    for (int i = 0; i < n; i++) {
        float r = px[i * 4] / 255.0f, g = px[i * 4 + 1] / 255.0f, b = px[i * 4 + 2] / 255.0f;
        float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
        float sat = mx > 0 ? (mx - mn) / mx : 0;
        float w = powf(sat * mx, 4);
        acc[0] += r * w; acc[1] += g * w; acc[2] += b * w; wsum += w;
        if (sat * mx > bs) { bs = sat * mx; best[0] = r; best[1] = g; best[2] = b; }
    }
    for (int c = 0; c < 3; c++) pal[2][c] = wsum > 1e-6f ? acc[c] / wsum : best[c];
    free(idx);
    free(lu);
}

static void *music_main(void *arg) {
    (void)arg;
    char cover_cache[512];
    const char *home = getenv("HOME");
    snprintf(cover_cache, sizeof cover_cache, "%s/.cache/mira", home ? home : "/tmp");
    mkdir(cover_cache, 0755);
    strncat(cover_cache, "/cover", sizeof cover_cache - strlen(cover_cache) - 1);
    char last_url[1024] = "";
    static char buf[65536];
    while (!quit) {
        bool playing = false;
        char url[1024] = "";
        if (run("dbus-send --session --dest=org.freedesktop.DBus --type=method_call --print-reply "
                "/org/freedesktop/DBus org.freedesktop.DBus.ListNames 2>/dev/null", buf, sizeof buf) == 0) {
            char names[8][128];
            int nn = 0;
            for (char *p = buf; nn < 8 && (p = strstr(p, "org.mpris.MediaPlayer2.")); ) {
                char *e = strchr(p, '"');
                if (!e) break;
                snprintf(names[nn++], 128, "%.*s", (int)(e - p), p);
                p = e;
            }
            for (int i = 0; i < nn && !playing; i++) {
                char cmd[768], out[256];
                snprintf(cmd, sizeof cmd,
                         "gdbus call --session --dest '%.127s' --object-path /org/mpris/MediaPlayer2 --method "
                         "org.freedesktop.DBus.Properties.Get org.mpris.MediaPlayer2.Player PlaybackStatus 2>/dev/null",
                         names[i]);
                if (run(cmd, out, sizeof out) != 0 || !strstr(out, "Playing")) continue;
                playing = true;
                snprintf(cmd, sizeof cmd,
                         "gdbus call --session --dest '%.127s' --object-path /org/mpris/MediaPlayer2 --method "
                         "org.freedesktop.DBus.Properties.Get org.mpris.MediaPlayer2.Player Metadata 2>/dev/null",
                         names[i]);
                if (run(cmd, buf, sizeof buf) == 0) {
                    char *a = strstr(buf, "'mpris:artUrl': <'");
                    if (a) {
                        a += 18;
                        char *e = strchr(a, '\'');
                        if (e) snprintf(url, sizeof url, "%.*s", (int)(e - a), a);
                    }
                }
            }
        }
        if (playing && url[0] && strcmp(url, last_url)) {
            snprintf(last_url, sizeof last_url, "%s", url);
            char path[1024] = "";
            if (!strncmp(url, "file://", 7)) {
                snprintf(path, sizeof path, "%s", url + 7);
                url_decode(path);
            } else if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)) {
                if (!strchr(url, '\'')) {
                    char cmd[1400];
                    snprintf(cmd, sizeof cmd, "curl -s --max-time 10 -o '%s' '%s'", cover_cache, url);
                    if (system(cmd) == 0) snprintf(path, sizeof path, "%s", cover_cache);
                }
            }
            uint8_t *px = path[0] ? wall_decode(path, 48, 48) : NULL;
            if (px) {
                float pal[4][3];
                palette(px, 48 * 48, pal);
                free(px);
                pthread_mutex_lock(&mu);
                memcpy(st.pal, pal, sizeof pal);
                st.gen++;
                pthread_mutex_unlock(&mu);
            }
        }
        pthread_mutex_lock(&mu);
        st.playing = playing && st.gen > 0 && !strcmp(url, last_url);
        pthread_mutex_unlock(&mu);
        for (int i = 0; i < 30 && !quit; i++) usleep(100000);
    }
    return NULL;
}

void music_start(void) {
    if (running) return;
    quit = false;
    running = pthread_create(&th, NULL, music_main, NULL) == 0;
}

void music_stop(void) {
    if (!running) return;
    quit = true;
    pthread_join(th, NULL);
    running = false;
    pthread_mutex_lock(&mu);
    st.playing = false;
    pthread_mutex_unlock(&mu);
}

MusicState music_get(void) {
    pthread_mutex_lock(&mu);
    MusicState s = st;
    pthread_mutex_unlock(&mu);
    return s;
}
