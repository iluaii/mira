#ifndef MIRA_FWM_H
#define MIRA_FWM_H

#include <stdbool.h>
#include <stdint.h>

#define MAX_WIN 12

typedef struct {
    int id;
    float tx, ty, tw, th;  /* target rect, normalised to the mirrored monitor */
    float x, y, w, h;      /* smoothed rect the shader sees */
    float strength;        /* 0..1, fades in on open and out on close */
    float focus, tfocus;
    float pulse;           /* spikes on open/focus/title, decays */
    float hue;             /* stable per app_id */
    bool alive;
    bool seen;
} Track;

typedef struct {
    /* what mira reacts to */
    float energy;              /* bumps on events, decays */
    double last_event;         /* monotonic seconds of the last meaningful event */
    int desktop;               /* desktop shown on the mirrored monitor */
    bool desktop_changed;      /* consumed by main */
    bool kick;                 /* window opened/closed: jolt the parameters */
    bool physics;              /* mirrored desktop is in physics mode: poll faster */
    float side;                /* -1: the mirrored monitor is to our left, +1: right */
    float pal[4][3];           /* dark, mid, accent, light */
    float tpal[4][3];
    Track tr[32];
    int ntr;

    /* plumbing */
    char output[64], mirror[64];
    int fd;                    /* subscribe pipe, -1 if not running */
    int pid;
    char buf[16384];
    int blen;
    double next_poll, next_retry;
    bool dirty;
} Fwm;

void fwm_init(Fwm *f, const char *output, const char *mirror, double now);
/* File descriptor to poll, or -1. */
int fwm_fd(Fwm *f);
/* Call when fwm_fd is readable. */
void fwm_read(Fwm *f, double now);
/* Periodic work + smoothing; call every frame with the frame's dt. */
void fwm_update(Fwm *f, double now, float dt);
/* Pack the windows for the shader: xywh in uWin, strength/focus/hue/pulse in uWinI. */
int fwm_pack(Fwm *f, float win[MAX_WIN][4], float wini[MAX_WIN][4]);
/* Fake windows and palette, for offline shots. */
void fwm_fake(Fwm *f);

#endif
