#ifndef MIRA_WL_H
#define MIRA_WL_H

#include <stdbool.h>
#include <stdint.h>

struct wl_display;
struct wl_surface;
struct wl_egl_window;

typedef struct {
    struct wl_output *o;
    uint32_t gname;
    char name[64];
    int w, h;          /* current mode */
} WlOut;

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *comp;
    struct zwlr_layer_shell_v1 *shell;
    WlOut outs[16];
    int nouts;
    struct wl_surface *surf;
    struct zwlr_layer_surface_v1 *ls;
    struct wl_egl_window *egl;
    int w, h;
    bool configured, resized, closed;
    bool frame_ready;
    char name[64];     /* output we ended up on */
} Wl;

/* Connects and puts a background layer on the named output (or the smallest
 * one if name is empty). Returns 0 on success. */
int wl_setup(Wl *w, const char *name, bool opaque);
/* Ask for a frame callback; call right before presenting. */
void wl_request_frame(Wl *w);
void wl_teardown(Wl *w);

#endif
