#define _GNU_SOURCE
#include "wall.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int read_line(const char *file, char *out, size_t n) {
    FILE *f = fopen(file, "r");
    if (!f) return -1;
    if (!fgets(out, (int)n, f)) { fclose(f); return -1; }
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
    return out[0] ? 0 : -1;
}

static int usable(char *path, size_t n) {
    if (path[0] == '~') {
        const char *home = getenv("HOME");
        char tmp[1024];
        snprintf(tmp, sizeof tmp, "%s%s", home ? home : "", path + 1);
        snprintf(path, n, "%s", tmp);
    }
    if (!strncmp(path, "fwm:", 4)) return 0; /* fwm's own scenes (space): not a file */
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int wall_find(const char *output, const char *override, char *path, size_t n) {
    if (override && *override) {
        snprintf(path, n, "%s", override);
        return usable(path, n) ? 0 : -1;
    }
    const char *xdg = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    char dir[512], file[600];
    if (xdg && *xdg) snprintf(dir, sizeof dir, "%s/fwm", xdg);
    else snprintf(dir, sizeof dir, "%s/.local/state/fwm", home ? home : ".");
    if (output && *output) {
        snprintf(file, sizeof file, "%s/wallpaper.%s", dir, output);
        if (read_line(file, path, n) == 0 && usable(path, n)) return 0;
    }
    snprintf(file, sizeof file, "%s/wallpaper", dir);
    if (read_line(file, path, n) == 0 && usable(path, n)) return 0;
    /* last resort: what fwm says its palette came from */
    FILE *p = popen("fwmctl theme 2>/dev/null", "r");
    if (p) {
        char buf[4096];
        size_t k = fread(buf, 1, sizeof buf - 1, p);
        buf[k] = 0;
        pclose(p);
        char *w = strstr(buf, "\"wallpaper\":\"");
        if (w) {
            w += 13;
            char *e = strchr(w, '"');
            if (e) {
                *e = 0;
                snprintf(path, n, "%s", w);
                if (usable(path, n)) return 0;
            }
        }
    }
    return -1;
}

uint8_t *wall_decode(const char *path, int w, int h) {
    char filter[128];
    snprintf(filter, sizeof filter, "scale=%d:%d:force_original_aspect_ratio=increase:flags=lanczos,crop=%d:%d", w, h,
             w, h);
    int pfd[2];
    if (pipe(pfd) < 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return NULL; }
    if (pid == 0) {
        dup2(pfd[1], 1);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        close(pfd[0]);
        close(pfd[1]);
        execlp("ffmpeg", "ffmpeg", "-v", "error", "-nostdin", "-i", path, "-vf", filter, "-frames:v", "1", "-f",
               "rawvideo", "-pix_fmt", "rgba", "-", (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    size_t need = (size_t)w * h * 4, got = 0;
    uint8_t *px = malloc(need);
    while (px && got < need) {
        ssize_t k = read(pfd[0], px + got, need - got);
        if (k <= 0) break;
        got += (size_t)k;
    }
    close(pfd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!px || got != need) { free(px); return NULL; }
    return px;
}

uint8_t *wall_fallback(const float pal[4][3], int w, int h) {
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
                /* a few soft stripes so there is something to bend */
                val *= 0.85f + 0.15f * sinf((u * 7 + v * 3) * 6.2831853f);
                p[c] = (uint8_t)(fminf(fmaxf(val, 0), 1) * 255);
            }
            p[3] = 255;
        }
    }
    return px;
}
