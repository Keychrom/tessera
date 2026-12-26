/* M10: wp_viewporter (viewporter v1) shim.
 *
 * Implements crop (set_source) and scale (set_destination) as double-buffered
 * surface state applied on wl_surface.commit, per protocols/viewporter.xml.
 */
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "server_shim.h"
#include "viewporter-server-protocol.h"

#include <stdio.h>
#include <stdlib.h>

#ifndef TESSERA_MAX_SURFACE_DIM
#define TESSERA_MAX_SURFACE_DIM 8192
#endif

struct ts_vp_ctx {
    struct wl_resource *res;      /* wp_viewport resource */
    ts_surface_ctx *sc;           /* borrowed; NULL once the wl_surface is destroyed */
    ts_server *server;
    struct wl_listener destroy_listener;
};

int ts_buffer_pixel_dims(struct wl_resource *buf, int32_t *out_w, int32_t *out_h) {
    if (!buf) {
        *out_w = 0;
        *out_h = 0;
        return 0;
    }
    struct wl_shm_buffer *shmb = wl_shm_buffer_get(buf);
    if (shmb) {
        *out_w = wl_shm_buffer_get_width(shmb);
        *out_h = wl_shm_buffer_get_height(shmb);
        return 1;
    }
    if (ts_dmabuf_is_buffer(buf) && ts_dmabuf_buffer_size(buf, out_w, out_h)) {
        return 1;
    }
    return 0;
}

static int vp_check_surface(struct wl_resource *r, struct ts_vp_ctx *vp) {
    if (!vp || !vp->sc) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE,
                               "the wl_surface associated with this wp_viewport was destroyed");
        return 0;
    }
    return 1;
}

static void vp_req_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void vp_req_set_source(struct wl_client *c, struct wl_resource *r,
                              int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    struct ts_vp_ctx *vp = (struct ts_vp_ctx *)wl_resource_get_user_data(r);
    if (!vp_check_surface(r, vp)) return;
    ts_surface_ctx *sc = vp->sc;
    if (x == -256 && y == -256 && w == -256 && h == -256) {
        sc->vp_p_src_set = 0;
        sc->vp_p_sx = sc->vp_p_sy = sc->vp_p_sw = sc->vp_p_sh = 0;
        return;
    }
    if (w <= 0 || h <= 0 || x < 0 || y < 0) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE,
                               "invalid source rectangle (%d,%d %dx%d)", x, y, w, h);
        return;
    }
    sc->vp_p_src_set = 1;
    sc->vp_p_sx = x;
    sc->vp_p_sy = y;
    sc->vp_p_sw = w;
    sc->vp_p_sh = h;
}

static void vp_req_set_destination(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    struct ts_vp_ctx *vp = (struct ts_vp_ctx *)wl_resource_get_user_data(r);
    if (!vp_check_surface(r, vp)) return;
    ts_surface_ctx *sc = vp->sc;
    if (w == -1 && h == -1) {
        sc->vp_p_dst_w = -1;
        sc->vp_p_dst_h = -1;
        return;
    }
    if (w <= 0 || h <= 0) {
        wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE,
                               "invalid destination size %dx%d", w, h);
        return;
    }
    sc->vp_p_dst_w = w;
    sc->vp_p_dst_h = h;
}

static const struct wp_viewport_interface vp_impl = {
    .destroy = vp_req_destroy,
    .set_source = vp_req_set_source,
    .set_destination = vp_req_set_destination,
};

/* Destroy listener on the wp_viewport resource: remove pending crop/scale so the
   state is cleared on the next wl_surface.commit, and allow re-creating a viewport. */
static void vp_on_resource_destroyed(struct wl_listener *l, void *data) {
    (void)data;
    struct ts_vp_ctx *vp = wl_container_of(l, vp, destroy_listener);
    if (vp->sc) {
        ts_surface_ctx *sc = vp->sc;
        if (sc->vp_ctx == vp) {
            sc->vp_ctx = NULL;
            sc->viewport_res = NULL;
        }
        sc->vp_p_src_set = 0;
        sc->vp_p_sx = sc->vp_p_sy = sc->vp_p_sw = sc->vp_p_sh = 0;
        sc->vp_p_dst_w = -1;
        sc->vp_p_dst_h = -1;
    }
    free(vp);
}

static void vpmgr_req_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void vpmgr_get_viewport(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s || !surface) return;
    if (wl_resource_get_client(surface) != c) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "surface belongs to another client");
        return;
    }
    ts_surface_ctx *sc = ts_server_find_surface_by_wl(s, surface);
    if (!sc) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "unknown surface");
        return;
    }
    if (sc->vp_ctx != NULL) {
        wl_resource_post_error(r, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS,
                               "wl_surface already has a wp_viewport object");
        return;
    }

    struct wl_resource *vr = wl_resource_create(c, &wp_viewport_interface, 1, id);
    struct ts_vp_ctx *vp = (struct ts_vp_ctx *)calloc(1, sizeof(*vp));
    if (!vr || !vp) {
        if (vr) wl_resource_destroy(vr);
        free(vp);
        wl_client_post_no_memory(c);
        return;
    }
    vp->res = vr;
    vp->sc = sc;
    vp->server = s;
    wl_resource_set_implementation(vr, &vp_impl, vp, NULL);
    vp->destroy_listener.notify = vp_on_resource_destroyed;
    wl_resource_add_destroy_listener(vr, &vp->destroy_listener);

    sc->vp_ctx = vp;
    sc->viewport_res = vr;
    sc->vp_p_src_set = 0;
    sc->vp_p_sx = sc->vp_p_sy = sc->vp_p_sw = sc->vp_p_sh = 0;
    sc->vp_p_dst_w = -1;
    sc->vp_p_dst_h = -1;
}

static const struct wp_viewporter_interface vpmgr_impl = {
    .destroy = vpmgr_req_destroy,
    .get_viewport = vpmgr_get_viewport,
};

static void vpmgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version > 1 ? 1 : version;
    struct wl_resource *r = wl_resource_create(client, &wp_viewporter_interface, v, id);
    if (r) wl_resource_set_implementation(r, &vpmgr_impl, data, NULL);
}

int ts_viewporter_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_viewporter = wl_global_create(s->display, &wp_viewporter_interface, 1, s, vpmgr_bind);
    return s->g_viewporter ? 0 : -1;
}

void ts_viewporter_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->vp_ctx) return;
    struct ts_vp_ctx *vp = (struct ts_vp_ctx *)sc->vp_ctx;
    vp->sc = NULL; /* wp_viewport object itself survives wl_surface; requests report no_surface */
    sc->vp_ctx = NULL;
    sc->viewport_res = NULL;
}

/* Apply double-buffered viewport state and compute pending logical size for a
   pending buffer attach. Returns 0 on success, non-zero after posting a protocol error. */
int ts_viewporter_on_commit(ts_surface_ctx *sc) {
    if (!sc) return 0;

    /* Fractional src size without destination is invalid regardless of NULL buffer. */
    int dst_set = (sc->vp_p_dst_w > 0 && sc->vp_p_dst_h > 0);
    int src_set = sc->vp_p_src_set;
    struct wl_resource *vp_res = sc->viewport_res;
    if (src_set && !dst_set &&
        ((sc->vp_p_sw & 0xff) != 0 || (sc->vp_p_sh & 0xff) != 0)) {
        if (vp_res) {
            wl_resource_post_error(vp_res, WP_VIEWPORT_ERROR_BAD_SIZE,
                                   "source size must be integer when destination size is unset");
        }
        return -1;
    }

    /* Promote viewport crop/scale to current state on commit. */
    sc->vp_c_src_set = sc->vp_p_src_set;
    sc->vp_c_sx = sc->vp_p_sx;
    sc->vp_c_sy = sc->vp_p_sy;
    sc->vp_c_sw = sc->vp_p_sw;
    sc->vp_c_sh = sc->vp_p_sh;
    sc->vp_c_dst_w = sc->vp_p_dst_w;
    sc->vp_c_dst_h = sc->vp_p_dst_h;
    dst_set = (sc->vp_c_dst_w > 0 && sc->vp_c_dst_h > 0);
    src_set = sc->vp_c_src_set;

    /* Resolve the buffer content active after this commit. Tessera releases and
       drops current_buffer once pixels are uploaded to the GPU texture, so for a
       commit without attach use the tracked base_buf_w/h + content_present. */
    int32_t bw = 0, bh = 0;
    int have_content = 0;
    if (sc->attached_pending) {
        if (!sc->has_buffer || !sc->pending_buffer) {
            sc->pending_w = 0;
            sc->pending_h = 0;
            return 0;
        }
        if (!ts_buffer_pixel_dims(sc->pending_buffer, &bw, &bh)) {
            bw = sc->base_buf_w;
            bh = sc->base_buf_h;
        }
        have_content = (bw > 0 && bh > 0);
    } else {
        bw = sc->base_buf_w;
        bh = sc->base_buf_h;
        have_content = sc->content_present && bw > 0 && bh > 0;
    }
    if (!have_content) {
        sc->pending_w = 0;
        sc->pending_h = 0;
        return 0;
    }
    int32_t scale = sc->pending_scale > 0 ? sc->pending_scale : 1;
    if (scale > 1 && (bw % scale != 0 || bh % scale != 0)) {
        wl_resource_post_error(sc->wl_res, WL_SURFACE_ERROR_INVALID_SIZE,
                               "buffer size %dx%d not divisible by buffer_scale %d", bw, bh, scale);
        return -1;
    }
    int32_t base_w = bw / scale;
    int32_t base_h = bh / scale;

    if (src_set) {
        int64_t right = (int64_t)sc->vp_c_sx + (int64_t)sc->vp_c_sw;
        int64_t bottom = (int64_t)sc->vp_c_sy + (int64_t)sc->vp_c_sh;
        if (sc->vp_c_sx < 0 || sc->vp_c_sy < 0 ||
            right > (int64_t)base_w * 256 || bottom > (int64_t)base_h * 256) {
            if (vp_res) {
                wl_resource_post_error(vp_res, WP_VIEWPORT_ERROR_OUT_OF_BUFFER,
                                       "source rectangle extends outside the surface content");
            }
            return -1;
        }
    }

    int32_t lw = base_w, lh = base_h;
    if (dst_set) {
        lw = sc->vp_c_dst_w;
        lh = sc->vp_c_dst_h;
    } else if (src_set) {
        lw = sc->vp_c_sw / 256;
        lh = sc->vp_c_sh / 256;
    }
    if (lw < 1 || lh < 1 || lw > TESSERA_MAX_SURFACE_DIM || lh > TESSERA_MAX_SURFACE_DIM) {
        wl_resource_post_error(sc->wl_res, WL_SURFACE_ERROR_INVALID_SIZE,
                               "invalid surface logical size %dx%d", lw, lh);
        return -1;
    }
    sc->pending_w = lw;
    sc->pending_h = lh;
    return 0;
}

/* Computes the texture UV rectangle for the currently committed source crop. */
void ts_surface_get_crop_uv(ts_server *s, uint64_t surface_id,
                            float *out_u0, float *out_v0, float *out_u1, float *out_v1) {
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    ts_surface_ctx *sc = s ? ts_server_find_surface(s, surface_id) : NULL;
    if (sc && sc->vp_c_src_set && sc->content_present) {
        int32_t bw = sc->base_buf_w, bh = sc->base_buf_h;
        if (sc->current_buffer) {
            ts_buffer_pixel_dims(sc->current_buffer, &bw, &bh);
        }
        if (bw > 0 && bh > 0) {
            double scale = (double)(sc->current_scale > 0 ? sc->current_scale : 1);
            double fu0 = ((double)sc->vp_c_sx / 256.0) * scale / (double)bw;
            double fu1 = ((double)((int64_t)sc->vp_c_sx + sc->vp_c_sw) / 256.0) * scale / (double)bw;
            double fv0 = ((double)sc->vp_c_sy / 256.0) * scale / (double)bh;
            double fv1 = ((double)((int64_t)sc->vp_c_sy + sc->vp_c_sh) / 256.0) * scale / (double)bh;
            if (fu0 < 0.0) fu0 = 0.0;
            if (fv0 < 0.0) fv0 = 0.0;
            if (fu1 > 1.0) fu1 = 1.0;
            if (fv1 > 1.0) fv1 = 1.0;
            if (fu1 > fu0 && fv1 > fv0) {
                u0 = (float)fu0; v0 = (float)fv0; u1 = (float)fu1; v1 = (float)fv1;
            }
        }
    }
    if (out_u0) *out_u0 = u0;
    if (out_v0) *out_v0 = v0;
    if (out_u1) *out_u1 = u1;
    if (out_v1) *out_v1 = v1;
}
