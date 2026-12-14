#ifndef MIRA_WL_H
#define MIRA_WL_H

#include <stdbool.h>
#include <stddef.h>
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

/* Watches another monitor through ext-image-copy-capture, small and slow. */
typedef struct {
    bool active;
    char name[64];
    struct ext_image_capture_source_v1 *src;
    struct ext_image_copy_capture_session_v1 *sess;
    struct ext_image_copy_capture_frame_v1 *frame;
    int bw, bh;
    uint32_t fmt;
    int fmt_score;
    bool constraints;      /* session told us size and format */
    struct wl_buffer *buf;
    uint8_t *data;
    size_t size;
    int buf_w, buf_h;
    double next;
    bool stopped;
    /* result */
    uint8_t *small;        /* RGBA, top row first */
    int sw, sh;
    bool fresh;            /* a new small frame is waiting to be uploaded */
    float avg[3];          /* mean colour, 0..1 */
    float motion;          /* how much changed since the last capture, 0..1 */
} WlCapture;

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *comp;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct zwlr_layer_shell_v1 *shell;
    struct ext_output_image_capture_source_manager_v1 *src_mgr;
    struct ext_image_copy_capture_manager_v1 *copy_mgr;
    WlOut outs[16];
    int nouts;
    struct wl_surface *surf;
    struct zwlr_layer_surface_v1 *ls;
    struct wl_egl_window *egl;
    int w, h;
    bool configured, resized, closed;
    bool frame_ready;
    char name[64];     /* output we ended up on */
    /* pointer on our surface */
    bool ptr_in;
    float ptr_x, ptr_y;  /* surface pixels */
    int clicks;          /* button presses so far; main compares */
    bool input;
    struct wl_cursor_theme *cursor_theme;
    struct wl_surface *cursor_surf;
    WlCapture cap;
} Wl;

/* Connects and puts a background layer on the named output (or the smallest
 * one if name is empty). Returns 0 on success. */
int wl_setup(Wl *w, const char *name, bool opaque);
/* Whether the pointer may land on mira (it then also eats clicks on that monitor's desktop). */
void wl_set_input(Wl *w, bool on);
/* Ask for a frame callback; call right before presenting. */
void wl_request_frame(Wl *w);
void wl_teardown(Wl *w);
/* Whether an output of this name is there now, with a mode. */
bool wl_has_output(Wl *w, const char *name);

/* Ambient capture of another output. */
void wl_capture_start(Wl *w, const char *output);
void wl_capture_tick(Wl *w, double now, float fps);
void wl_capture_stop(Wl *w);

#endif
