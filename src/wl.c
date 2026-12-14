#define _GNU_SOURCE
#include "wl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>

#include "ext-image-capture-source-v1-protocol.h"
#include "ext-image-copy-capture-v1-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

/* ---------- outputs ---------- */

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                         int32_t sub, const char *make, const char *model, int32_t tr) {}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    WlOut *out = d;
    if (flags & WL_OUTPUT_MODE_CURRENT) { out->w = w; out->h = h; }
}
static void out_done(void *d, struct wl_output *o) {}
static void out_scale(void *d, struct wl_output *o, int32_t s) {}
static void out_name(void *d, struct wl_output *o, const char *name) {
    WlOut *out = d;
    snprintf(out->name, sizeof out->name, "%s", name);
}
static void out_desc(void *d, struct wl_output *o, const char *desc) {}

static const struct wl_output_listener out_listener = {
    .geometry = out_geometry, .mode = out_mode, .done = out_done,
    .scale = out_scale, .name = out_name, .description = out_desc,
};

/* ---------- pointer ---------- */

static void set_cursor(Wl *w, uint32_t serial) {
    if (!w->cursor_theme) {
        w->cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), 24, w->shm);
        w->cursor_surf = wl_compositor_create_surface(w->comp);
    }
    if (!w->cursor_theme) return;
    struct wl_cursor *c = wl_cursor_theme_get_cursor(w->cursor_theme, "default");
    if (!c) c = wl_cursor_theme_get_cursor(w->cursor_theme, "left_ptr");
    if (!c || !c->image_count) return;
    struct wl_cursor_image *img = c->images[0];
    wl_surface_attach(w->cursor_surf, wl_cursor_image_get_buffer(img), 0, 0);
    wl_surface_damage_buffer(w->cursor_surf, 0, 0, img->width, img->height);
    wl_surface_commit(w->cursor_surf);
    wl_pointer_set_cursor(w->pointer, serial, w->cursor_surf, img->hotspot_x, img->hotspot_y);
}

static void p_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    Wl *w = d;
    if (s != w->surf) return;
    w->ptr_in = true;
    w->ptr_x = wl_fixed_to_double(x);
    w->ptr_y = wl_fixed_to_double(y);
    set_cursor(w, serial);
}
static void p_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) { ((Wl *)d)->ptr_in = false; }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    Wl *w = d;
    w->ptr_x = wl_fixed_to_double(x);
    w->ptr_y = wl_fixed_to_double(y);
}
static void p_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t state) {
    Wl *w = d;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED && w->ptr_in) w->clicks++;
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {}
static void p_frame(void *d, struct wl_pointer *p) {}
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) {}
static void p_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {}
static void p_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {}
static void p_axis_v120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {}
static void p_axis_dir(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir) {}
static void p_warp(void *d, struct wl_pointer *p, wl_fixed_t x, wl_fixed_t y) {
    Wl *w = d;
    w->ptr_x = wl_fixed_to_double(x);
    w->ptr_y = wl_fixed_to_double(y);
}
static const struct wl_pointer_listener pointer_listener = {
    p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_axis_source, p_axis_stop, p_axis_discrete,
    p_axis_v120, p_axis_dir, p_warp,
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
    Wl *w = d;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !w->pointer) {
        w->pointer = wl_seat_get_pointer(s);
        wl_pointer_add_listener(w->pointer, &pointer_listener, w);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) {}
static const struct wl_seat_listener seat_listener = {seat_caps, seat_name};

/* ---------- registry ---------- */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    Wl *w = data;
#define MIN(a, b) ((a) < (b) ? (a) : (b))
    if (!strcmp(iface, wl_compositor_interface.name)) {
        w->comp = wl_registry_bind(r, name, &wl_compositor_interface, MIN(ver, 4));
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        w->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, wl_seat_interface.name) && !w->seat) {
        w->seat = wl_registry_bind(r, name, &wl_seat_interface, MIN(ver, 5));
        wl_seat_add_listener(w->seat, &seat_listener, w);
    } else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) {
        w->shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, MIN(ver, 4));
    } else if (!strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name)) {
        w->src_mgr = wl_registry_bind(r, name, &ext_output_image_capture_source_manager_v1_interface, 1);
    } else if (!strcmp(iface, ext_image_copy_capture_manager_v1_interface.name)) {
        w->copy_mgr = wl_registry_bind(r, name, &ext_image_copy_capture_manager_v1_interface, 1);
    } else if (!strcmp(iface, wl_output_interface.name) && w->nouts < 16) {
        WlOut *o = &w->outs[w->nouts++];
        memset(o, 0, sizeof *o);
        o->gname = name;
        o->o = wl_registry_bind(r, name, &wl_output_interface, MIN(ver, 4));
        wl_output_add_listener(o->o, &out_listener, o);
    }
#undef MIN
}
static void reg_remove(void *data, struct wl_registry *r, uint32_t name) {
    Wl *w = data;
    for (int i = 0; i < w->nouts; i++) {
        if (w->outs[i].gname != name) continue;
        if (!strcmp(w->outs[i].name, w->name)) w->closed = true;
        /* drop it, so a monitor that comes back (after a VT switch or sleep) gets a fresh slot */
        if (w->outs[i].o) wl_output_destroy(w->outs[i].o);
        for (int j = i; j + 1 < w->nouts; j++) {
            w->outs[j] = w->outs[j + 1];
            wl_output_set_user_data(w->outs[j].o, &w->outs[j]);
        }
        w->nouts--;
        break;
    }
}

bool wl_has_output(Wl *w, const char *name) {
    for (int i = 0; i < w->nouts; i++)
        if (!strcmp(w->outs[i].name, name) && w->outs[i].w > 0 && w->outs[i].h > 0) return true;
    return false;
}
static const struct wl_registry_listener reg_listener = {reg_global, reg_remove};

/* ---------- layer surface ---------- */

static void ls_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    Wl *wl = data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if ((int)w != wl->w || (int)h != wl->h) {
        wl->w = (int)w;
        wl->h = (int)h;
        wl->resized = true;
        if (wl->egl) wl_egl_window_resize(wl->egl, wl->w, wl->h, 0, 0);
    }
    wl->configured = true;
}
static void ls_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    ((Wl *)data)->closed = true;
}
static const struct zwlr_layer_surface_v1_listener ls_listener = {ls_configure, ls_closed};

static void frame_done(void *data, struct wl_callback *cb, uint32_t t) {
    ((Wl *)data)->frame_ready = true;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_listener = {frame_done};

void wl_request_frame(Wl *w) {
    w->frame_ready = false;
    struct wl_callback *cb = wl_surface_frame(w->surf);
    wl_callback_add_listener(cb, &frame_listener, w);
}

void wl_set_input(Wl *w, bool on) {
    if (w->input == on && w->configured) return;
    w->input = on;
    struct wl_region *r = wl_compositor_create_region(w->comp);
    if (on) wl_region_add(r, 0, 0, 1 << 15, 1 << 15);
    wl_surface_set_input_region(w->surf, r);
    wl_region_destroy(r);
    if (!on) w->ptr_in = false;
    if (w->configured) wl_surface_commit(w->surf);
}

int wl_setup(Wl *w, const char *name, bool opaque) {
    memset(w, 0, sizeof *w);
    w->dpy = wl_display_connect(NULL);
    if (!w->dpy) { fprintf(stderr, "mira: no Wayland display\n"); return -1; }
    w->reg = wl_display_get_registry(w->dpy);
    wl_registry_add_listener(w->reg, &reg_listener, w);
    wl_display_roundtrip(w->dpy);
    wl_display_roundtrip(w->dpy); /* output names and modes */
    if (!w->comp || !w->shell) { fprintf(stderr, "mira: compositor lacks wlr-layer-shell\n"); return -1; }

    WlOut *out = NULL;
    if (name && *name) {
        for (int i = 0; i < w->nouts; i++) if (!strcmp(w->outs[i].name, name)) out = &w->outs[i];
        if (!out) {
            fprintf(stderr, "mira: no output '%s'; have:", name);
            for (int i = 0; i < w->nouts; i++) fprintf(stderr, " %s", w->outs[i].name);
            fprintf(stderr, "\n");
            return -1;
        }
    } else {
        for (int i = 0; i < w->nouts; i++)
            if (!out || w->outs[i].w * w->outs[i].h < out->w * out->h) out = &w->outs[i];
        if (!out) { fprintf(stderr, "mira: no outputs\n"); return -1; }
    }
    snprintf(w->name, sizeof w->name, "%s", out->name);

    w->surf = wl_compositor_create_surface(w->comp);
    wl_set_input(w, false);
    if (opaque) {
        struct wl_region *all = wl_compositor_create_region(w->comp);
        wl_region_add(all, 0, 0, 1 << 15, 1 << 15);
        wl_surface_set_opaque_region(w->surf, all);
        wl_region_destroy(all);
    }
    w->ls = zwlr_layer_shell_v1_get_layer_surface(w->shell, w->surf, out->o,
                                                  ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "mira");
    zwlr_layer_surface_v1_add_listener(w->ls, &ls_listener, w);
    zwlr_layer_surface_v1_set_anchor(w->ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(w->ls, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(w->ls, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_size(w->ls, 0, 0);
    wl_surface_commit(w->surf);
    while (!w->configured && !w->closed && wl_display_dispatch(w->dpy) != -1) {}
    if (w->closed || w->w <= 0 || w->h <= 0) { fprintf(stderr, "mira: layer surface refused\n"); return -1; }
    w->egl = wl_egl_window_create(w->surf, w->w, w->h);
    w->resized = false;
    w->frame_ready = true;
    return 0;
}

/* ---------- ambient capture ---------- */

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* little-endian wl_shm formats we can read, and whether red is the low byte */
static int fmt_score(uint32_t f) {
    switch (f) {
    case WL_SHM_FORMAT_XRGB8888: return 4;
    case WL_SHM_FORMAT_ARGB8888: return 3;
    case WL_SHM_FORMAT_XBGR8888: return 2;
    case WL_SHM_FORMAT_ABGR8888: return 1;
    default: return 0;
    }
}

static void cap_free_buffer(WlCapture *c) {
    if (c->buf) wl_buffer_destroy(c->buf);
    if (c->data) munmap(c->data, c->size);
    c->buf = NULL;
    c->data = NULL;
}

static void s_size(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h) {
    Wl *wl = d;
    wl->cap.bw = (int)w;
    wl->cap.bh = (int)h;
}
static void s_shm(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f) {
    WlCapture *c = &((Wl *)d)->cap;
    if (fmt_score(f) > c->fmt_score) { c->fmt_score = fmt_score(f); c->fmt = f; }
}
static void s_dev(void *d, struct ext_image_copy_capture_session_v1 *s, struct wl_array *a) {}
static void s_dmabuf(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f, struct wl_array *m) {}
static void s_done(void *d, struct ext_image_copy_capture_session_v1 *s) { ((Wl *)d)->cap.constraints = true; }
static void s_stopped(void *d, struct ext_image_copy_capture_session_v1 *s) { ((Wl *)d)->cap.stopped = true; }
static const struct ext_image_copy_capture_session_v1_listener sess_listener = {
    s_size, s_shm, s_dev, s_dmabuf, s_done, s_stopped,
};

static void downsample(WlCapture *c) {
    int f = (c->buf_w + 479) / 480;
    if (f < 1) f = 1;
    int sw = c->buf_w / f, sh = c->buf_h / f;
    if (sw < 1 || sh < 1) return;
    if (!c->small || c->sw != sw || c->sh != sh) {
        free(c->small);
        c->small = calloc((size_t)sw * sh, 4);
        c->sw = sw;
        c->sh = sh;
    }
    bool bgr = c->fmt == WL_SHM_FORMAT_XRGB8888 || c->fmt == WL_SHM_FORMAT_ARGB8888;
    int stride = c->buf_w * 4;
    double sum[3] = {0}, diff = 0;
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            unsigned acc[3] = {0};
            for (int yy = 0; yy < f; yy++) {
                const uint8_t *row = c->data + (size_t)(y * f + yy) * stride + (size_t)x * f * 4;
                for (int xx = 0; xx < f; xx++) {
                    acc[0] += row[xx * 4 + 0];
                    acc[1] += row[xx * 4 + 1];
                    acc[2] += row[xx * 4 + 2];
                }
            }
            uint8_t *o = c->small + ((size_t)y * sw + x) * 4;
            int n = f * f;
            uint8_t r = (uint8_t)(acc[bgr ? 2 : 0] / n), g = (uint8_t)(acc[1] / n), b = (uint8_t)(acc[bgr ? 0 : 2] / n);
            diff += abs(o[0] - r) + abs(o[1] - g) + abs(o[2] - b);
            o[0] = r; o[1] = g; o[2] = b; o[3] = 255;
            sum[0] += r; sum[1] += g; sum[2] += b;
        }
    }
    double n = (double)sw * sh;
    for (int k = 0; k < 3; k++) c->avg[k] = (float)(sum[k] / n / 255.0);
    /* mean per-channel change, scaled so a playing film reads around 0.3..1 */
    float m = (float)(diff / (n * 3 * 255.0) * 25.0);
    c->motion = m > 1 ? 1 : m;
    c->fresh = true;
}

static void f_transform(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t t) {}
static void f_damage(void *d, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h) {}
static void f_time(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t a, uint32_t b, uint32_t c) {}
static void f_ready(void *d, struct ext_image_copy_capture_frame_v1 *f) {
    WlCapture *c = &((Wl *)d)->cap;
    downsample(c);
    ext_image_copy_capture_frame_v1_destroy(f);
    c->frame = NULL;
}
static void f_failed(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
    WlCapture *c = &((Wl *)d)->cap;
    ext_image_copy_capture_frame_v1_destroy(f);
    c->frame = NULL;
    if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED) c->stopped = true;
    if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS) cap_free_buffer(c);
    c->next = mono() + 1.0;
}
static const struct ext_image_copy_capture_frame_v1_listener frame_cap_listener = {
    f_transform, f_damage, f_time, f_ready, f_failed,
};

static void cap_close(Wl *w) {
    WlCapture *c = &w->cap;
    if (c->frame) ext_image_copy_capture_frame_v1_destroy(c->frame);
    if (c->sess) ext_image_copy_capture_session_v1_destroy(c->sess);
    if (c->src) ext_image_capture_source_v1_destroy(c->src);
    c->frame = NULL;
    c->sess = NULL;
    c->src = NULL;
    cap_free_buffer(c);
    c->constraints = false;
    c->fmt_score = 0;
}

static bool cap_open(Wl *w) {
    WlCapture *c = &w->cap;
    if (!w->src_mgr || !w->copy_mgr || !w->shm) return false;
    struct wl_output *out = NULL;
    for (int i = 0; i < w->nouts; i++) {
        bool want = c->name[0] ? !strcmp(w->outs[i].name, c->name) : strcmp(w->outs[i].name, w->name) != 0;
        if (want) { out = w->outs[i].o; break; }
    }
    if (!out) return false;
    c->src = ext_output_image_capture_source_manager_v1_create_source(w->src_mgr, out);
    c->sess = ext_image_copy_capture_manager_v1_create_session(w->copy_mgr, c->src, 0);
    ext_image_copy_capture_session_v1_add_listener(c->sess, &sess_listener, w);
    c->stopped = false;
    return true;
}

void wl_capture_start(Wl *w, const char *output) {
    WlCapture *c = &w->cap;
    if (c->active) return;
    snprintf(c->name, sizeof c->name, "%s", output ? output : "");
    c->active = cap_open(w);
    if (!c->active) fprintf(stderr, "mira: ambient capture unavailable\n");
    c->next = 0;
}

void wl_capture_stop(Wl *w) {
    if (!w->cap.active) return;
    cap_close(w);
    w->cap.active = false;
}

void wl_capture_tick(Wl *w, double now, float fps) {
    WlCapture *c = &w->cap;
    if (!c->active || c->frame) return;
    if (c->stopped) {
        /* the output went away or changed: start over in a while */
        if (now < c->next) return;
        cap_close(w);
        if (!cap_open(w)) { c->next = now + 5; return; }
    }
    if (!c->constraints || now < c->next || c->fmt_score == 0 || c->bw <= 0) return;
    if (!c->buf || c->buf_w != c->bw || c->buf_h != c->bh) {
        cap_free_buffer(c);
        int stride = c->bw * 4;
        c->size = (size_t)stride * c->bh;
        int fd = memfd_create("mira-capture", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, (off_t)c->size) < 0) { if (fd >= 0) close(fd); c->next = now + 5; return; }
        c->data = mmap(NULL, c->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (c->data == MAP_FAILED) { c->data = NULL; close(fd); c->next = now + 5; return; }
        struct wl_shm_pool *pool = wl_shm_create_pool(w->shm, fd, (int32_t)c->size);
        c->buf = wl_shm_pool_create_buffer(pool, 0, c->bw, c->bh, stride, c->fmt);
        wl_shm_pool_destroy(pool);
        close(fd);
        c->buf_w = c->bw;
        c->buf_h = c->bh;
    }
    c->frame = ext_image_copy_capture_session_v1_create_frame(c->sess);
    ext_image_copy_capture_frame_v1_add_listener(c->frame, &frame_cap_listener, w);
    ext_image_copy_capture_frame_v1_attach_buffer(c->frame, c->buf);
    ext_image_copy_capture_frame_v1_damage_buffer(c->frame, 0, 0, c->bw, c->bh);
    ext_image_copy_capture_frame_v1_capture(c->frame);
    c->next = now + 1.0 / fps;
}

void wl_teardown(Wl *w) {
    wl_capture_stop(w);
    if (w->egl) wl_egl_window_destroy(w->egl);
    if (w->ls) zwlr_layer_surface_v1_destroy(w->ls);
    if (w->surf) wl_surface_destroy(w->surf);
    if (w->cursor_theme) wl_cursor_theme_destroy(w->cursor_theme);
    if (w->dpy) wl_display_disconnect(w->dpy);
}
