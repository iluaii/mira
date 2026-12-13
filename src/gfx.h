#ifndef MIRA_GFX_H
#define MIRA_GFX_H

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wl_display;
struct wl_egl_window;

typedef struct {
    GLuint prog;
    GLint uRes, uT, uEnergy, uP, uWin, uWinI, uNWin, uPal, uPrev, uWall;
} SceneProg;

typedef struct {
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface surf;      /* EGL_NO_SURFACE when offscreen */
    int w, h;             /* screen */
    int rw, rh;           /* render resolution */
    GLuint vao;
    GLuint comp, blit;
    GLint c_uA, c_uB, c_uMix, c_uT, c_uStyle;
    GLint b_uTex, b_uRes, b_uOpacity, b_uT;
    SceneProg scene[2];
    GLuint fbo_scene[2], tex_scene[2];
    GLuint fbo_out[2], tex_out[2];
    int cur;
    GLuint fbo_screen, rb_screen;   /* offscreen target for shots */
    GLenum ifmt, type;
    GLuint wall;
    int wall_w, wall_h;
} Gfx;

typedef struct {
    float t, energy, mix, clock;
    int style;
    float P[16];
    float win[12][4], wini[12][4];
    int nwin;
    float pal[4][3];
    float opacity;
} FrameIn;

int gfx_init_wayland(Gfx *g, struct wl_display *d, struct wl_egl_window *win, bool alpha);
int gfx_init_offscreen(Gfx *g);
void gfx_resize(Gfx *g, int w, int h, float scale);
/* Compiles a scene into slot 0 or 1. Returns 0 on success; err gets the log. */
int gfx_load(Gfx *g, int slot, const char *src, char *err, size_t en);
/* Replaces the wallpaper texture (RGBA8, top row first). */
void gfx_set_wall(Gfx *g, const uint8_t *rgba, int w, int h);
/* Slot 1 becomes slot 0 (after a crossfade finished). */
void gfx_promote(Gfx *g);
void gfx_render(Gfx *g, const FrameIn *in, bool two);
void gfx_present(Gfx *g);
/* Offscreen only: read the final image, bottom-up RGBA8. */
void gfx_read(Gfx *g, uint8_t *rgba);

#endif
