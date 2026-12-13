#include "gfx.h"
#include "gen.h"

#include <EGL/eglext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-egl.h>

static GLuint shader(GLenum type, const char *src, char *err, size_t en) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        if (err) glGetShaderInfoLog(s, (GLsizei)en, NULL, err);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint program(const char *fs, char *err, size_t en) {
    GLuint v = shader(GL_VERTEX_SHADER, gen_vertex_src, err, en);
    if (!v) return 0;
    GLuint f = shader(GL_FRAGMENT_SHADER, fs, err, en);
    if (!f) { glDeleteShader(v); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        if (err) glGetProgramInfoLog(p, (GLsizei)en, NULL, err);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static int common_init(Gfx *g) {
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    if (ext && (strstr(ext, "GL_EXT_color_buffer_float") || strstr(ext, "GL_EXT_color_buffer_half_float"))) {
        g->ifmt = GL_RGBA16F;
        g->type = GL_HALF_FLOAT;
    } else {
        g->ifmt = GL_RGBA8;
        g->type = GL_UNSIGNED_BYTE;
    }
    glGenVertexArrays(1, &g->vao);
    char err[4096];
    g->comp = program(gen_composite_src, err, sizeof err);
    if (!g->comp) { fprintf(stderr, "mira: composite shader: %s\n", err); return -1; }
    g->blit = program(gen_blit_src, err, sizeof err);
    if (!g->blit) { fprintf(stderr, "mira: blit shader: %s\n", err); return -1; }
    g->c_uA = glGetUniformLocation(g->comp, "uA");
    g->c_uB = glGetUniformLocation(g->comp, "uB");
    g->c_uMix = glGetUniformLocation(g->comp, "uMix");
    g->c_uT = glGetUniformLocation(g->comp, "uT");
    g->c_uStyle = glGetUniformLocation(g->comp, "uStyle");
    g->b_uTex = glGetUniformLocation(g->blit, "uTex");
    g->b_uRes = glGetUniformLocation(g->blit, "uRes");
    g->b_uOpacity = glGetUniformLocation(g->blit, "uOpacity");
    g->b_uT = glGetUniformLocation(g->blit, "uT");
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    return 0;
}

int gfx_init_wayland(Gfx *g, struct wl_display *d, struct wl_egl_window *win, bool alpha) {
    memset(g, 0, sizeof *g);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    g->dpy = gpd ? gpd(EGL_PLATFORM_WAYLAND_KHR, d, NULL) : eglGetDisplay((EGLNativeDisplayType)d);
    if (g->dpy == EGL_NO_DISPLAY || !eglInitialize(g->dpy, NULL, NULL)) { fprintf(stderr, "mira: no EGL display\n"); return -1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint attr[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                     EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, alpha ? 8 : 0,
                     EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    if (!eglChooseConfig(g->dpy, attr, &cfg, 1, &n) || n < 1) { fprintf(stderr, "mira: no EGL config\n"); return -1; }
    EGLint cattr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
    g->ctx = eglCreateContext(g->dpy, cfg, EGL_NO_CONTEXT, cattr);
    if (g->ctx == EGL_NO_CONTEXT) { fprintf(stderr, "mira: no GLES3 context\n"); return -1; }
    g->surf = eglCreateWindowSurface(g->dpy, cfg, (EGLNativeWindowType)win, NULL);
    if (g->surf == EGL_NO_SURFACE) { fprintf(stderr, "mira: no EGL surface\n"); return -1; }
    eglMakeCurrent(g->dpy, g->surf, g->surf, g->ctx);
    eglSwapInterval(g->dpy, 0);
    return common_init(g);
}

int gfx_init_offscreen(Gfx *g) {
    memset(g, 0, sizeof *g);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (!gpd) { fprintf(stderr, "mira: eglGetPlatformDisplayEXT missing\n"); return -1; }
    g->dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (g->dpy == EGL_NO_DISPLAY || !eglInitialize(g->dpy, NULL, NULL)) { fprintf(stderr, "mira: no surfaceless EGL\n"); return -1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint cattr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
    g->ctx = eglCreateContext(g->dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, cattr);
    if (g->ctx == EGL_NO_CONTEXT) { fprintf(stderr, "mira: no GLES3 context\n"); return -1; }
    g->surf = EGL_NO_SURFACE;
    eglMakeCurrent(g->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, g->ctx);
    return common_init(g);
}

static void make_target(Gfx *g, GLuint *fbo, GLuint *tex, int w, int h) {
    if (*tex) glDeleteTextures(1, tex);
    if (*fbo) glDeleteFramebuffers(1, fbo);
    glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, g->ifmt, w, h, 0, GL_RGBA, g->type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

void gfx_resize(Gfx *g, int w, int h, float scale) {
    g->w = w;
    g->h = h;
    g->rw = (int)(w * scale + 0.5f);
    g->rh = (int)(h * scale + 0.5f);
    if (g->rw < 16) g->rw = 16;
    if (g->rh < 16) g->rh = 16;
    for (int i = 0; i < 2; i++) {
        make_target(g, &g->fbo_scene[i], &g->tex_scene[i], g->rw, g->rh);
        make_target(g, &g->fbo_out[i], &g->tex_out[i], g->rw, g->rh);
    }
    if (g->surf == EGL_NO_SURFACE) {
        if (g->rb_screen) glDeleteRenderbuffers(1, &g->rb_screen);
        if (g->fbo_screen) glDeleteFramebuffers(1, &g->fbo_screen);
        glGenRenderbuffers(1, &g->rb_screen);
        glBindRenderbuffer(GL_RENDERBUFFER, g->rb_screen);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
        glGenFramebuffers(1, &g->fbo_screen);
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_screen);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g->rb_screen);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

int gfx_load(Gfx *g, int slot, const char *src, char *err, size_t en) {
    GLuint p = program(src, err, en);
    if (!p) return -1;
    SceneProg *s = &g->scene[slot];
    if (s->prog) glDeleteProgram(s->prog);
    s->prog = p;
    s->uRes = glGetUniformLocation(p, "uRes");
    s->uT = glGetUniformLocation(p, "uT");
    s->uEnergy = glGetUniformLocation(p, "uEnergy");
    s->uP = glGetUniformLocation(p, "uP");
    s->uWin = glGetUniformLocation(p, "uWin");
    s->uWinI = glGetUniformLocation(p, "uWinI");
    s->uNWin = glGetUniformLocation(p, "uNWin");
    s->uPal = glGetUniformLocation(p, "uPal");
    s->uPrev = glGetUniformLocation(p, "uPrev");
    s->uWall = glGetUniformLocation(p, "uWall");
    return 0;
}

void gfx_set_wall(Gfx *g, const uint8_t *rgba, int w, int h) {
    if (!g->wall) glGenTextures(1, &g->wall);
    glBindTexture(GL_TEXTURE_2D, g->wall);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
    g->wall_w = w;
    g->wall_h = h;
}

void gfx_promote(Gfx *g) {
    if (g->scene[0].prog) glDeleteProgram(g->scene[0].prog);
    g->scene[0] = g->scene[1];
    memset(&g->scene[1], 0, sizeof g->scene[1]);
    /* swap the scene targets so slot 0's last frame is the one we just showed */
    GLuint f = g->fbo_scene[0], t = g->tex_scene[0];
    g->fbo_scene[0] = g->fbo_scene[1]; g->tex_scene[0] = g->tex_scene[1];
    g->fbo_scene[1] = f; g->tex_scene[1] = t;
}

void gfx_render(Gfx *g, const FrameIn *in, bool two) {
    glBindVertexArray(g->vao);
    glViewport(0, 0, g->rw, g->rh);
    int n = two && g->scene[1].prog ? 2 : 1;
    for (int i = 0; i < n; i++) {
        SceneProg *s = &g->scene[i];
        if (!s->prog) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_scene[i]);
        glUseProgram(s->prog);
        glUniform2f(s->uRes, (float)g->rw, (float)g->rh);
        glUniform1f(s->uT, in->t);
        glUniform1f(s->uEnergy, in->energy);
        glUniform4fv(s->uP, 4, in->P);
        glUniform4fv(s->uWin, 12, &in->win[0][0]);
        glUniform4fv(s->uWinI, 12, &in->wini[0][0]);
        glUniform1i(s->uNWin, in->nwin);
        glUniform3fv(s->uPal, 4, &in->pal[0][0]);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g->tex_out[g->cur]);
        glUniform1i(s->uPrev, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g->wall);
        glUniform1i(s->uWall, 1);
        glActiveTexture(GL_TEXTURE0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    int next = g->cur ^ 1;
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_out[next]);
    glUseProgram(g->comp);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g->tex_scene[0]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, g->tex_scene[n == 2 ? 1 : 0]);
    glUniform1i(g->c_uA, 0);
    glUniform1i(g->c_uB, 1);
    glUniform1f(g->c_uMix, n == 2 ? in->mix : 0.0f);
    glUniform1f(g->c_uT, in->clock);
    glUniform1i(g->c_uStyle, in->style);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    g->cur = next;

    glBindFramebuffer(GL_FRAMEBUFFER, g->surf == EGL_NO_SURFACE ? g->fbo_screen : 0);
    glViewport(0, 0, g->w, g->h);
    glUseProgram(g->blit);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g->tex_out[g->cur]);
    glUniform1i(g->b_uTex, 0);
    glUniform2f(g->b_uRes, (float)g->w, (float)g->h);
    glUniform1f(g->b_uOpacity, in->opacity);
    glUniform1f(g->b_uT, in->clock);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void gfx_present(Gfx *g) {
    if (g->surf != EGL_NO_SURFACE) eglSwapBuffers(g->dpy, g->surf);
}

void gfx_read(Gfx *g, uint8_t *rgba) {
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_screen);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, g->w, g->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}
