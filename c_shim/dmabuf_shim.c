#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "linux-dmabuf-v1-server-protocol.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif

/* Advertise stable linux-dmabuf v3: create_immed (v2) + modifier event (v3),
   without requiring v4 dmabuf_feedback objects. */
#define TESSERA_DMABUF_VERSION 3
#define TESSERA_DMABUF_MAX_DIM 8192

typedef struct {
    int fd; /* owned by params until params destroy */
    uint32_t offset;
    uint32_t stride;
    uint64_t modifier;
    int set;
} Ts_Dmabuf_Plane;

typedef struct {
    ts_server *srv;
    int used;
    Ts_Dmabuf_Plane planes[4];
} Ts_Dmabuf_Params;
static inline ts_server *ts_srv_from_resource(struct wl_resource *r) {
    Ts_Dmabuf_Params *p = (Ts_Dmabuf_Params *)wl_resource_get_user_data(r);
    return p ? p->srv : NULL;
}

typedef struct {
    int fd; /* dup'd fd owned by this wl_buffer */
    int32_t w, h;
    uint32_t fmt; /* internal convention: 0 = ARGB8888, 1 = XRGB8888 */
    uint32_t stride, offset;
    uint64_t modifier;
    int y_invert;
} Ts_Dmabuf_WlBuf;

static const struct wl_buffer_interface dmabuf_buffer_impl;
static const struct zwp_linux_buffer_params_v1_interface params_impl;
static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl;

int ts_dmabuf_is_buffer(struct wl_resource *buf) {
    if (!buf) return 0;
    return wl_resource_instance_of(buf, &wl_buffer_interface, &dmabuf_buffer_impl) ? 1 : 0;
}

int ts_dmabuf_buffer_size(struct wl_resource *buf, int32_t *out_w, int32_t *out_h) {
    if (!ts_dmabuf_is_buffer(buf)) return 0;
    Ts_Dmabuf_WlBuf *wb = (Ts_Dmabuf_WlBuf *)wl_resource_get_user_data(buf);
    if (!wb || wb->w <= 0 || wb->h <= 0) return 0;
    if (out_w) *out_w = wb->w;
    if (out_h) *out_h = wb->h;
    return 1;
}

static int internal_fmt_from_drm(uint32_t drm_fmt) {
    if (drm_fmt == DRM_FORMAT_ARGB8888) return 0;
    if (drm_fmt == DRM_FORMAT_XRGB8888) return 1;
    return -1;
}

static void dmabuf_wlbuf_dtor(struct wl_resource *r) {
    Ts_Dmabuf_WlBuf *wb = r ? (Ts_Dmabuf_WlBuf *)wl_resource_get_user_data(r) : NULL;
    if (!wb) return;
    if (wb->fd >= 0) close(wb->fd);
    wb->fd = -1;
    free(wb);
    wl_resource_set_user_data(r, NULL);
}

static void wlbuf_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct wl_buffer_interface dmabuf_buffer_impl = {
    .destroy = wlbuf_handle_destroy,
};

/* Validate static client arguments; returns 0 on success or protocol error enum value.
   Sets *out_runtime_only = 1 if arguments are well-formed but modifier is unsupported
   (non-fatal 'failed' event on create). */
static int validate_dmabuf_params(Ts_Dmabuf_Params *p, int32_t w, int32_t h,
                                  uint32_t format, uint32_t flags, int *out_runtime_only) {
    *out_runtime_only = 0;
    if (w <= 0 || h <= 0 || w > TESSERA_DMABUF_MAX_DIM || h > TESSERA_DMABUF_MAX_DIM) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS;
    }
    if (internal_fmt_from_drm(format) < 0) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT;
    }
    /* Only progressive single-plane formats; reject interlaced/bottom_first flags. */
    if (flags & ~ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT;
    }
    if (!p->planes[0].set) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE;
    }
    for (int i = 1; i < 4; i++) {
        if (p->planes[i].set) return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE;
    }
    Ts_Dmabuf_Plane *pl = &p->planes[0];
    if (pl->stride < (uint32_t)w * 4u || (pl->stride % 4u) != 0 || (pl->offset % 4u) != 0) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS;
    }
    if ((uint64_t)pl->offset + (uint64_t)pl->stride * (uint64_t)h > (1ULL << 40)) {
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS;
    }
    struct stat st;
    if (fstat(pl->fd, &st) == 0 && st.st_size > 0) {
        if ((uint64_t)pl->offset + (uint64_t)pl->stride * (uint64_t)h > (uint64_t)st.st_size) {
            return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS;
        }
    }
    /* Only LINEAR modifier advertised; non-zero modifiers are a runtime rejection. */
    if (pl->modifier != DRM_FORMAT_MOD_LINEAR) {
        *out_runtime_only = 1;
        return ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT;
    }
    return 0;
}

static struct wl_resource *make_dmabuf_wlbuffer(ts_server *srv, struct wl_client *client, uint32_t id,
                                                Ts_Dmabuf_Params *p, int32_t w, int32_t h,
                                                uint32_t format, uint32_t flags) {
    struct wl_resource *res = wl_resource_create(client, &wl_buffer_interface, 1, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return NULL;
    }
    Ts_Dmabuf_WlBuf *wb = (Ts_Dmabuf_WlBuf *)calloc(1, sizeof(*wb));
    if (!wb) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return NULL;
    }
    int dfd = dup(p->planes[0].fd);
    if (dfd < 0) {
        free(wb);
        wl_resource_destroy(res);
        return NULL;
    }
    wb->fd = dfd;
    wb->w = w;
    wb->h = h;
    wb->fmt = (uint32_t)internal_fmt_from_drm(format);
    wb->stride = p->planes[0].stride;
    wb->offset = p->planes[0].offset;
    wb->modifier = p->planes[0].modifier;
    wb->y_invert = (flags & ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT) ? 1 : 0;
    wl_resource_set_implementation(res, &dmabuf_buffer_impl, wb, dmabuf_wlbuf_dtor);
    if (srv) srv->dmabuf_created_total++;
    return res;
}

static void params_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void params_handle_add(struct wl_client *client, struct wl_resource *r, int fd,
                              uint32_t plane_idx, uint32_t offset, uint32_t stride,
                              uint32_t modifier_hi, uint32_t modifier_lo) {
    (void)client;
    Ts_Dmabuf_Params *p = (Ts_Dmabuf_Params *)wl_resource_get_user_data(r);
    if (!p) { if (fd >= 0) close(fd); return; }

    int err = 0;
    const char *msg = NULL;
    if (p->used) {
        err = ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED;
        msg = "params already used";
    } else if (plane_idx >= 4) {
        err = ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX;
        msg = "plane index out of range";
    } else if (p->planes[plane_idx].set) {
        err = ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET;
        msg = "plane already set";
    } else if (fd < 0) {
        err = ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS;
        msg = "invalid dmabuf fd";
    }
    if (err != 0) {
        if (fd >= 0) close(fd); /* fd ownership belongs to receiver even on error */
        wl_resource_post_error(r, (uint32_t)err, "%s", msg);
        return;
    }
    p->planes[plane_idx].fd = fd;
    p->planes[plane_idx].offset = offset;
    p->planes[plane_idx].stride = stride;
    p->planes[plane_idx].modifier = ((uint64_t)modifier_hi << 32) | (uint64_t)modifier_lo;
    p->planes[plane_idx].set = 1;
}

static void params_handle_create(struct wl_client *client, struct wl_resource *r,
                                 int32_t width, int32_t height, uint32_t format, uint32_t flags) {
    Ts_Dmabuf_Params *p = (Ts_Dmabuf_Params *)wl_resource_get_user_data(r);
    if (!p) return;
    if (p->used) {
        wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "params already used");
        return;
    }
    p->used = 1;
    int runtime_only = 0;
    int err = validate_dmabuf_params(p, width, height, format, flags, &runtime_only);
    if (err != 0 && !runtime_only) {
        wl_resource_post_error(r, (uint32_t)err, "invalid dmabuf buffer parameters (0x%x)", err);
        return;
    }
    if (err != 0 && runtime_only) {
        /* Non-obvious / unadvertised modifier sharing failure: non-fatal per spec. */
        zwp_linux_buffer_params_v1_send_failed(r);
        return;
    }
    struct wl_resource *bres = make_dmabuf_wlbuffer(ts_srv_from_resource(r), client, 0, p, width, height, format, flags);
    if (!bres) {
        zwp_linux_buffer_params_v1_send_failed(r);
        return;
    }
    zwp_linux_buffer_params_v1_send_created(r, bres);
}

static void params_handle_create_immed(struct wl_client *client, struct wl_resource *r,
                                       uint32_t buffer_id, int32_t width, int32_t height,
                                       uint32_t format, uint32_t flags) {
    Ts_Dmabuf_Params *p = (Ts_Dmabuf_Params *)wl_resource_get_user_data(r);
    if (!p) return;
    if (p->used) {
        wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "params already used");
        return;
    }
    p->used = 1;
    int runtime_only = 0;
    int err = validate_dmabuf_params(p, width, height, format, flags, &runtime_only);
    if (err != 0) {
        if (runtime_only) err = ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER;
        wl_resource_post_error(r, (uint32_t)err, "invalid dmabuf parameters for create_immed (0x%x)", err);
        return;
    }
    struct wl_resource *bres = make_dmabuf_wlbuffer(ts_srv_from_resource(r), client, buffer_id, p, width, height, format, flags);
    if (!bres) {
        wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "failed to allocate wl_buffer");
        return;
    }
}

static const struct zwp_linux_buffer_params_v1_interface params_impl = {
    .destroy = params_handle_destroy,
    .add = params_handle_add,
    .create = params_handle_create,
    .create_immed = params_handle_create_immed,
};

static void params_dtor(struct wl_resource *r) {
    Ts_Dmabuf_Params *p = r ? (Ts_Dmabuf_Params *)wl_resource_get_user_data(r) : NULL;
    if (!p) return;
    for (int i = 0; i < 4; i++) {
        if (p->planes[i].set && p->planes[i].fd >= 0) close(p->planes[i].fd);
    }
    wl_resource_set_user_data(r, NULL);
    free(p);
}

static void dmabuf_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void dmabuf_handle_create_params(struct wl_client *client, struct wl_resource *r, uint32_t params_id) {
    int ver = wl_resource_get_version(r);
    if (ver > TESSERA_DMABUF_VERSION) ver = TESSERA_DMABUF_VERSION;
    struct wl_resource *pr = wl_resource_create(client, &zwp_linux_buffer_params_v1_interface, ver, params_id);
    if (!pr) {
        wl_client_post_no_memory(client);
        return;
    }
    Ts_Dmabuf_Params *p = (Ts_Dmabuf_Params *)calloc(1, sizeof(*p));
    if (!p) {
        wl_resource_destroy(pr);
        wl_client_post_no_memory(client);
        return;
    }
    p->srv = (ts_server *)wl_resource_get_user_data(r);
    for (int i = 0; i < 4; i++) p->planes[i].fd = -1;
    wl_resource_set_implementation(pr, &params_impl, p, params_dtor);
}

static void dmabuf_handle_get_default_feedback(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    (void)client; (void)id;
    wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_METHOD, "get_default_feedback requires zwp_linux_dmabuf_v1 v4 (advertised version is 3)");
}

static void dmabuf_handle_get_surface_feedback(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
    (void)client; (void)id; (void)surface;
    wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_METHOD, "get_surface_feedback requires zwp_linux_dmabuf_v1 v4 (advertised version is 3)");
}

static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
    .destroy = dmabuf_handle_destroy,
    .create_params = dmabuf_handle_create_params,
    .get_default_feedback = dmabuf_handle_get_default_feedback,
    .get_surface_feedback = dmabuf_handle_get_surface_feedback,
};

static void dmabuf_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    uint32_t ver = version > TESSERA_DMABUF_VERSION ? TESSERA_DMABUF_VERSION : version;
    struct wl_resource *r = wl_resource_create(client, &zwp_linux_dmabuf_v1_interface, ver, id);
    if (!r) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(r, &dmabuf_impl, data, NULL);
    /* format events carry DRM fourcc codes (NOT wl_shm.format values). */
    zwp_linux_dmabuf_v1_send_format(r, DRM_FORMAT_ARGB8888);
    zwp_linux_dmabuf_v1_send_format(r, DRM_FORMAT_XRGB8888);
    if (ver >= 3) {
        zwp_linux_dmabuf_v1_send_modifier(r, DRM_FORMAT_ARGB8888, 0, 0); /* DRM_FORMAT_MOD_LINEAR */
        zwp_linux_dmabuf_v1_send_modifier(r, DRM_FORMAT_XRGB8888, 0, 0);
    }
}

int ts_dmabuf_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_linux_dmabuf = wl_global_create(s->display, &zwp_linux_dmabuf_v1_interface,
                                         TESSERA_DMABUF_VERSION, s, dmabuf_bind);
    return s->g_linux_dmabuf ? 0 : -1;
}

/* ---------------- Current dmabuf inspection & import ---------------- */

static Ts_Dmabuf_WlBuf *current_dmabuf_wlbuf(ts_server *s, uint64_t surface_id, ts_surface_ctx **out_sc) {
    if (!s) return NULL;
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (out_sc) *out_sc = sc;
    if (!sc || !sc->current_buffer || !ts_dmabuf_is_buffer(sc->current_buffer)) return NULL;
    return (Ts_Dmabuf_WlBuf *)wl_resource_get_user_data(sc->current_buffer);
}

int ts_surface_is_dmabuf_current(ts_server *s, uint64_t surface_id) {
    return current_dmabuf_wlbuf(s, surface_id, NULL) != NULL ? 1 : 0;
}

int ts_dmabuf_gpu_import_count(ts_server *s) { return s ? s->dmabuf_gpu_import_total : 0; }
int ts_dmabuf_mmap_import_count(ts_server *s) { return s ? s->dmabuf_mmap_import_total : 0; }
int ts_dmabuf_created_count(ts_server *s) {
    if (!s) return 0;
    return s->dmabuf_created_total;
}

/* EGLImage -> GLES texture import. Requires current EGL/GLES context. */
uint32_t ts_dmabuf_import_to_texture(ts_server *s, uint64_t surface_id,
                                     int32_t *out_w, int32_t *out_h,
                                     uint32_t *out_format, int32_t *out_vflip) {
    ts_surface_ctx *sc = NULL;
    Ts_Dmabuf_WlBuf *wb = current_dmabuf_wlbuf(s, surface_id, &sc);
    if (!wb || !sc) return 0;

    static int resolved = 0;
    static int has_import = 0;
    static int has_mods = 0;
    static PFNEGLCREATEIMAGEKHRPROC p_create_image = NULL;
    static PFNEGLDESTROYIMAGEKHRPROC p_destroy_image = NULL;
    static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_tex_image = NULL;

    if (!resolved) {
        resolved = 1;
        EGLDisplay dpy0 = eglGetCurrentDisplay();
        if (dpy0 != EGL_NO_DISPLAY) {
            const char *ext = eglQueryString(dpy0, EGL_EXTENSIONS);
            has_import = ext && strstr(ext, "EGL_EXT_image_dma_buf_import") != NULL;
            has_mods = ext && strstr(ext, "EGL_EXT_image_dma_buf_import_modifiers") != NULL;
        }
        p_create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
        p_destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
        p_tex_image = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    }

    EGLDisplay dpy = eglGetCurrentDisplay();
    if (dpy == EGL_NO_DISPLAY || !has_import || !p_create_image || !p_destroy_image || !p_tex_image) {
        return 0;
    }

    uint32_t fourcc = (wb->fmt == 0) ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
    EGLint attr[24];
    int a = 0;
    attr[a++] = EGL_WIDTH; attr[a++] = wb->w;
    attr[a++] = EGL_HEIGHT; attr[a++] = wb->h;
    attr[a++] = EGL_LINUX_DRM_FOURCC_EXT; attr[a++] = (EGLint)fourcc;
    attr[a++] = EGL_DMA_BUF_PLANE0_FD_EXT; attr[a++] = wb->fd;
    attr[a++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; attr[a++] = (EGLint)wb->offset;
    attr[a++] = EGL_DMA_BUF_PLANE0_PITCH_EXT; attr[a++] = (EGLint)wb->stride;
    if (has_mods) {
        attr[a++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; attr[a++] = (EGLint)(wb->modifier & 0xffffffffu);
        attr[a++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; attr[a++] = (EGLint)(wb->modifier >> 32);
    }
    attr[a] = EGL_NONE;

    EGLImageKHR img = p_create_image(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attr);
    if (img == EGL_NO_IMAGE_KHR || img == NULL) {
        return 0;
    }

    GLuint tid = 0;
    glGenTextures(1, &tid);
    glBindTexture(GL_TEXTURE_2D, tid);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    /* glEGLImageTargetTexture2DOES binds the dmabuf-backed storage to the texture;
       the texture retains its own reference after binding. */
    p_tex_image(GL_TEXTURE_2D, (GLeglImageOES)img);
    p_destroy_image(dpy, img);

    if (tid == 0 || glGetError() != GL_NO_ERROR) {
        if (tid) glDeleteTextures(1, &tid);
        return 0;
    }

    /* Keep sc->current_buffer referenced until the next commit replaces it
       (or the client destroys it), so the client cannot overwrite the dmabuf
       backing our texture before the texture is retired. */
    s->dmabuf_gpu_import_total++;

    if (out_w) *out_w = wb->w;
    if (out_h) *out_h = wb->h;
    if (out_format) *out_format = wb->fmt; /* 0=ARGB, 1=XRGB -> Odin is_xrgb */
    if (out_vflip) *out_vflip = wb->y_invert;
    return (uint32_t)tid;
}

/* CPU mmap fallback for linear dmabufs when EGLImage import is unavailable. */
int ts_surface_copy_dmabuf_pixels(ts_server *s, uint64_t surface_id,
                                  uint32_t *out_pixels, size_t out_cap,
                                  int32_t *out_w, int32_t *out_h,
                                  uint32_t *out_format, int32_t *out_vflip) {
    ts_surface_ctx *sc = NULL;
    Ts_Dmabuf_WlBuf *wb = current_dmabuf_wlbuf(s, surface_id, &sc);
    if (!wb || !sc || !out_pixels) return -1;

    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) page = 4096;
    size_t base_off = (size_t)((uint64_t)wb->offset & ~((uint64_t)page - 1u));
    size_t delta = (size_t)wb->offset - base_off;
    size_t map_len = delta + (size_t)wb->stride * (size_t)wb->h;
    void *base = mmap(NULL, map_len, PROT_READ, MAP_SHARED, wb->fd, (off_t)base_off);
    if (base == MAP_FAILED || !base) return -2;

    int32_t scale = sc->current_scale > 0 ? sc->current_scale : 1;
    int32_t lw = wb->w / scale, lh = wb->h / scale;
    size_t cap_px = out_cap / 4u;
    int ok = -4;
    if (lw > 0 && lh > 0 && wb->w % scale == 0 && wb->h % scale == 0 && (size_t)(lw * lh) <= cap_px) {
        const uint8_t *src = (const uint8_t *)base + delta;
        for (int32_t y = 0; y < lh; y++) {
            const uint8_t *srow = src + (size_t)(y * scale) * wb->stride;
            uint8_t *drow = (uint8_t *)out_pixels + (size_t)y * lw * 4u;
            if (scale == 1) {
                memcpy(drow, srow, (size_t)lw * 4u);
            } else {
                for (int32_t x = 0; x < lw; x++) memcpy(drow + x * 4, srow + x * scale * 4, 4);
            }
        }
        ok = 0;
    }
    munmap(base, map_len);
    if (ok == 0) {
        wl_buffer_send_release(sc->current_buffer);
        sc->current_buffer = NULL;
        s->dmabuf_mmap_import_total++;
        if (out_w) *out_w = lw;
        if (out_h) *out_h = lh;
        if (out_format) *out_format = wb->fmt;
        if (out_vflip) *out_vflip = wb->y_invert;
    }
    return ok;
}
