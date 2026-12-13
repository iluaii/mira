#include "wl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include <wayland-egl.h>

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

/* ---------- registry ---------- */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    Wl *w = data;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        w->comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) {
        w->shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
    } else if (!strcmp(iface, wl_output_interface.name) && w->nouts < 16) {
        WlOut *o = &w->outs[w->nouts++];
        memset(o, 0, sizeof *o);
        o->gname = name;
        o->o = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
        wl_output_add_listener(o->o, &out_listener, o);
    }
}
static void reg_remove(void *data, struct wl_registry *r, uint32_t name) {
    Wl *w = data;
    for (int i = 0; i < w->nouts; i++)
        if (w->outs[i].gname == name && !strcmp(w->outs[i].name, w->name)) w->closed = true;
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
    /* clicks fall through to the desktop */
    struct wl_region *empty = wl_compositor_create_region(w->comp);
    wl_surface_set_input_region(w->surf, empty);
    wl_region_destroy(empty);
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

void wl_teardown(Wl *w) {
    if (w->egl) wl_egl_window_destroy(w->egl);
    if (w->ls) zwlr_layer_surface_v1_destroy(w->ls);
    if (w->surf) wl_surface_destroy(w->surf);
    if (w->dpy) wl_display_disconnect(w->dpy);
}
