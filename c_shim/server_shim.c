#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "xdg_shim.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define TESSERA_COMPOSITOR_VERSION 4
#define TESSERA_OUTPUT_VERSION 3
#define TESSERA_SEAT_VERSION 7
#define TESSERA_MAX_SURFACE_DIM 8192

static volatile sig_atomic_t g_quit = 0;
static ts_server *g_active_server = NULL;

static uint32_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(((uint64_t)ts.tv_sec * 1000u) + (uint64_t)ts.tv_nsec / 1000000u);
}

uint32_t ts_server_next_serial(ts_server *s) {
    return wl_display_next_serial(s->display);
}

struct wl_display *ts_server_wl_display(ts_server *s) {
    return s->display;
}

int ts_server_get_event_loop_fd(ts_server *s) {
    return wl_event_loop_get_fd(s->loop);
}

void ts_server_flush_clients(ts_server *s) {
    if (s && s->display) wl_display_flush_clients(s->display);
}

ts_surface_ctx *ts_server_find_surface(ts_server *s, uint64_t surface_id) {
    if (!s) return NULL;
    ts_surface_ctx *sc;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (sc->id == surface_id) return sc;
    }
    return NULL;
}

ts_surface_ctx *ts_server_find_surface_by_wl(ts_server *s, struct wl_resource *wl_surface) {
    if (!s || !wl_surface) return NULL;
    ts_surface_ctx *sc;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (sc->wl_res == wl_surface) return sc;
    }
    return NULL;
}

static void remove_frame_cb(ts_surface_ctx *sc, struct wl_resource *cb) {
    for (size_t i = 0; i < sc->frame_len; i++) {
        if (sc->frame_cbs[i] == cb) {
            memmove(sc->frame_cbs + i, sc->frame_cbs + i + 1, (sc->frame_len - i - 1) * sizeof(*sc->frame_cbs));
            sc->frame_len--;
            return;
        }
    }
}

void ts_flush_frame_callbacks(ts_surface_ctx *sc) {
    if (!sc || sc->frame_len == 0) return;
    uint32_t now = monotonic_ms();
    size_t n = sc->frame_len;
    struct wl_resource **copy = malloc(n * sizeof(*copy));
    if (!copy) return;
    memcpy(copy, sc->frame_cbs, n * sizeof(*copy));
    for (size_t i = 0; i < n; i++) {
        int alive = 0;
        for (size_t j = 0; j < sc->frame_len; j++) {
            if (sc->frame_cbs[j] == copy[i]) { alive = 1; break; }
        }
        if (!alive) continue;
        wl_callback_send_done(copy[i], now);
        wl_resource_destroy(copy[i]);
    }
    free(copy);
}

struct tracked_cb {
    ts_surface_ctx *sc;
    struct wl_resource *res;
    struct wl_listener destroy_listener;
};

static void tracked_cb_destroy(struct wl_listener *l, void *data) {
    struct tracked_cb *tc = wl_container_of(l, tc, destroy_listener);
    (void)data;
    if (tc->sc) remove_frame_cb(tc->sc, tc->res);
    free(tc);
}

static void surface_release_pending(ts_surface_ctx *sc) {
    if (sc->pending_buffer) {
        wl_buffer_send_release(sc->pending_buffer);
        sc->pending_buffer = NULL;
    }
}

static void surface_release_current(ts_surface_ctx *sc) {
    if (sc->current_buffer) {
        wl_buffer_send_release(sc->current_buffer);
        sc->current_buffer = NULL;
    }
}

/* ---------------- wl_surface ---------------- */

static void surface_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void surface_handle_attach(struct wl_client *client, struct wl_resource *r,
                                  struct wl_resource *buffer, int32_t x, int32_t y) {
    (void)client; (void)x; (void)y;
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (!sc) return;
    surface_release_pending(sc);
    sc->pending_buffer = buffer;
    sc->has_buffer = buffer != NULL;
    if (buffer) {
        struct wl_shm_buffer *shmb = wl_shm_buffer_get(buffer);
        if (!shmb) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "non-SHM buffers are not supported yet");
            return;
        }
        int32_t w = wl_shm_buffer_get_width(shmb);
        int32_t h = wl_shm_buffer_get_height(shmb);
        if (w <= 0 || h <= 0 || w > TESSERA_MAX_SURFACE_DIM || h > TESSERA_MAX_SURFACE_DIM) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "invalid buffer size %dx%d", w, h);
            return;
        }
        int32_t scale = sc->pending_scale > 0 ? sc->pending_scale : 1;
        if (w % scale != 0 || h % scale != 0) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size not divisible by scale");
            return;
        }
        sc->pending_w = w / scale;
        sc->pending_h = h / scale;
    }
}

static void surface_handle_damage(struct wl_client *client, struct wl_resource *r,
                                  int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static void surface_handle_frame(struct wl_client *client, struct wl_resource *r, uint32_t callback) {
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    struct wl_resource *cb = wl_resource_create(client, &wl_callback_interface, 1, callback);
    if (!cb) {
        wl_client_post_implementation_error(client, "cannot allocate frame callback");
        return;
    }
    struct tracked_cb *tc = calloc(1, sizeof(*tc));
    if (!sc || !tc) {
        if (tc) free(tc);
        wl_resource_destroy(cb);
        return;
    }
    if (sc->frame_len == sc->frame_cap) {
        size_t ncap = sc->frame_cap ? sc->frame_cap * 2 : 8;
        struct wl_resource **next = realloc(sc->frame_cbs, ncap * sizeof(*next));
        if (!next) {
            free(tc);
            wl_resource_destroy(cb);
            return;
        }
        sc->frame_cbs = next;
        sc->frame_cap = ncap;
    }
    tc->sc = sc;
    tc->res = cb;
    tc->destroy_listener.notify = tracked_cb_destroy;
    wl_resource_add_destroy_listener(cb, &tc->destroy_listener);
    sc->frame_cbs[sc->frame_len++] = cb;
}

static void surface_handle_set_region(struct wl_client *client, struct wl_resource *r,
                                      struct wl_resource *region) {
    (void)client; (void)r; (void)region;
}

static void surface_handle_commit(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (!sc) return;

    if (sc->role == 3) {
        /* M1: subsurfaces are not composited; release buffers immediately. */
        if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
        surface_release_pending(sc);
        sc->has_buffer = 0;
        ts_flush_frame_callbacks(sc);
        return;
    }

    if (ts_xdg_on_surface_commit(sc)) {
        surface_release_pending(sc);
        sc->has_buffer = 0;
        /* Always fire frame callbacks even when the buffer is held/rejected so the
           client is never left waiting indefinitely on wl_surface.frame callbacks. */
        ts_flush_frame_callbacks(sc);
        return;
    }

    surface_release_current(sc);
    sc->current_buffer = sc->pending_buffer;
    sc->pending_buffer = NULL;
    sc->current_w = sc->has_buffer ? sc->pending_w : 0;
    sc->current_h = sc->has_buffer ? sc->pending_h : 0;
    sc->current_scale = sc->pending_scale;
    int has_buf = sc->has_buffer;
    sc->has_buffer = 0;

    if (sc->server->hooks.on_surface_committed) {
        sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->current_w, sc->current_h, has_buf);
    }
    ts_flush_frame_callbacks(sc);
}

static void surface_handle_set_buffer_transform(struct wl_client *client, struct wl_resource *r, int32_t transform) {
    (void)client; (void)r; (void)transform;
}

static void surface_handle_set_buffer_scale(struct wl_client *client, struct wl_resource *r, int32_t scale) {
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (!sc) return;
    if (scale < 1 || scale > 4) {
        wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SCALE, "invalid buffer scale %d", scale);
        return;
    }
    sc->pending_scale = scale;
}

static void surface_handle_offset(struct wl_client *client, struct wl_resource *r, int32_t dx, int32_t dy) {
    (void)client; (void)r; (void)dx; (void)dy;
}

static const struct wl_surface_interface surface_impl = {
    .destroy = surface_handle_destroy,
    .attach = surface_handle_attach,
    .damage = surface_handle_damage,
    .frame = surface_handle_frame,
    .set_opaque_region = surface_handle_set_region,
    .set_input_region = surface_handle_set_region,
    .commit = surface_handle_commit,
    .set_buffer_transform = surface_handle_set_buffer_transform,
    .set_buffer_scale = surface_handle_set_buffer_scale,
    .damage_buffer = surface_handle_damage,
    .offset = surface_handle_offset,
};

static void surface_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    ts_surface_ctx *sc = wl_container_of(l, sc, destroy_listener);
    ts_server *srv = sc->server;
    uint64_t sid = sc->id;

    ts_xdg_on_surface_destroyed(sc);

    if (srv->kb_focus_id == sid) {
        srv->kb_focus_id = 0;
    }
    if (srv->ptr_focus_id == sid) {
        srv->ptr_focus_id = 0;
    }
    if (srv->hooks.on_surface_destroyed) {
        srv->hooks.on_surface_destroyed(srv->user, sid);
    }

    surface_release_pending(sc);
    surface_release_current(sc);
    ts_flush_frame_callbacks(sc);
    free(sc->frame_cbs);
    wl_list_remove(&sc->link);
    wl_list_remove(&sc->destroy_listener.link);
    free(sc);
}

static void compositor_create_surface(struct wl_client *client, struct wl_resource *cr, uint32_t id) {
    ts_server *srv = (ts_server *)wl_resource_get_user_data(cr);
    if (!srv) return;
    ts_surface_ctx *sc = calloc(1, sizeof(*sc));
    if (!sc) {
        wl_client_post_implementation_error(client, "out of memory");
        return;
    }
    uint32_t version = wl_resource_get_version(cr);
    uint32_t surf_ver = version < 4 ? version : 4;
    struct wl_resource *sr = wl_resource_create(client, &wl_surface_interface, surf_ver, id);
    if (!sr) {
        free(sc);
        wl_client_post_implementation_error(client, "cannot create wl_surface");
        return;
    }
    sc->id = ++srv->next_surface_id;
    sc->server = srv;
    sc->wl_res = sr;
    sc->pending_scale = 1;
    sc->current_scale = 1;
    wl_list_init(&sc->link);
    wl_list_insert(&srv->surfaces, &sc->link);

    wl_resource_set_implementation(sr, &surface_impl, sc, NULL);
    sc->destroy_listener.notify = surface_on_destroy;
    wl_resource_add_destroy_listener(sr, &sc->destroy_listener);

    /* Role is unknown at wl_surface_create time; Odin window list is notified on role creation
       or first mapped commit. Keep on_surface_created for compatibility only on xdg_toplevel role creation. */
}

/* ---------------- wl_subcompositor (minimal stub for clients requiring global) ---------------- */

static void subsurface_destroy_cb(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (sc && sc->sub_res == r) {
        sc->sub_res = NULL;
        sc->sub_parent = NULL;
        sc->role = 0;
    }
    wl_resource_destroy(r);
}
static void subsurface_set_position(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) {
    (void)c; (void)x; (void)y;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    (void)sc;
}
static void subsurface_place_above(struct wl_client *c, struct wl_resource *r, struct wl_resource *sib) {
    (void)c; (void)r; (void)sib;
}
static void subsurface_place_below(struct wl_client *c, struct wl_resource *r, struct wl_resource *sib) {
    (void)c; (void)r; (void)sib;
}
static void subsurface_set_sync(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void subsurface_set_desync(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }

static const struct wl_subsurface_interface subsurface_impl = {
    .destroy = subsurface_destroy_cb,
    .set_position = subsurface_set_position,
    .place_above = subsurface_place_above,
    .place_below = subsurface_place_below,
    .set_sync = subsurface_set_sync,
    .set_desync = subsurface_set_desync,
};

static void subsurface_on_destroy_resource(struct wl_listener *l, void *data) {
    (void)data;
    ts_surface_ctx *sc = wl_container_of(l, sc, sub_destroy_listener);
    sc->sub_res = NULL;
    sc->sub_parent = NULL;
    if (sc->role == 3) sc->role = 0;
}

static void subcomp_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void subcomp_get_subsurface(struct wl_client *client, struct wl_resource *scr, uint32_t id,
                                   struct wl_resource *surf, struct wl_resource *parent) {
    ts_surface_ctx *sc = wl_resource_get_user_data(surf);
    ts_surface_ctx *psc = wl_resource_get_user_data(parent);
    if (!sc || !psc || sc == psc || sc->role != 0 || sc->xds || sc->sub_res) {
        wl_resource_post_error(scr, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "invalid subsurface");
        return;
    }
    struct wl_resource *r = wl_resource_create(client, &wl_subsurface_interface, 1, id);
    if (!r) return;
    sc->role = 3;
    sc->sub_parent = psc;
    sc->sub_res = r;
    sc->sub_destroy_listener.notify = subsurface_on_destroy_resource;
    wl_resource_set_implementation(r, &subsurface_impl, sc, NULL);
    wl_resource_add_destroy_listener(r, &sc->sub_destroy_listener);
}

static const struct wl_subcompositor_interface subcomp_impl = {
    .destroy = subcomp_destroy,
    .get_subsurface = subcomp_get_subsurface,
};

/* ---------------- wl_data_device_manager (minimal stub for clipboard-less clients like foot) ---------------- */

static void data_offer_noop_accept(struct wl_client *c, struct wl_resource *r, uint32_t serial, const char *mime) {
    (void)c; (void)r; (void)serial; (void)mime;
}
static void data_offer_receive(struct wl_client *c, struct wl_resource *r, const char *mime, int32_t fd) {
    (void)c; (void)r; (void)mime;
    if (fd >= 0) close(fd);
}
static void data_offer_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void data_offer_finish(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void data_offer_set_actions(struct wl_client *c, struct wl_resource *r, uint32_t a, uint32_t pref) {
    (void)c; (void)r; (void)a; (void)pref;
}
static const struct wl_data_offer_interface data_offer_impl __attribute__((unused)) = {
    .accept = data_offer_noop_accept,
    .receive = data_offer_receive,
    .destroy = data_offer_destroy,
    .finish = data_offer_finish,
    .set_actions = data_offer_set_actions,
};

static void data_source_offer(struct wl_client *c, struct wl_resource *r, const char *mime) { (void)c; (void)r; (void)mime; }
static void data_source_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void data_source_set_actions(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; (void)r; (void)a; }
static const struct wl_data_source_interface data_source_impl = {
    .offer = data_source_offer,
    .destroy = data_source_destroy,
    .set_actions = data_source_set_actions,
};

static void data_device_start_drag(struct wl_client *c, struct wl_resource *r, struct wl_resource *src,
                                   struct wl_resource *orig, struct wl_resource *icon, uint32_t serial) {
    (void)c; (void)r; (void)src; (void)orig; (void)icon; (void)serial;
}
static void data_device_set_selection(struct wl_client *c, struct wl_resource *r, struct wl_resource *src, uint32_t serial) {
    (void)c; (void)r; (void)src; (void)serial;
}
static void data_device_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_data_device_interface data_device_impl = {
    .start_drag = data_device_start_drag,
    .set_selection = data_device_set_selection,
    .release = data_device_release,
};

static void ddm_create_data_source(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    (void)r;
    struct wl_resource *ds = wl_resource_create(client, &wl_data_source_interface, 3, id);
    if (ds) wl_resource_set_implementation(ds, &data_source_impl, NULL, NULL);
}
static void ddm_get_data_device(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *seat) {
    (void)r; (void)seat;
    uint32_t ver = wl_resource_get_version(r);
    if (ver > 3) ver = 3;
    struct wl_resource *dd = wl_resource_create(client, &wl_data_device_interface, ver, id);
    if (dd) wl_resource_set_implementation(dd, &data_device_impl, NULL, NULL);
}
static const struct wl_data_device_manager_interface ddm_impl = {
    .create_data_source = ddm_create_data_source,
    .get_data_device = ddm_get_data_device,
};
static void ddm_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    uint32_t v = version < 3 ? version : 3;
    struct wl_resource *r = wl_resource_create(client, &wl_data_device_manager_interface, v, id);
    if (r) wl_resource_set_implementation(r, &ddm_impl, NULL, NULL);
}

static void subcomp_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    uint32_t v = version < 1 ? version : 1;
    struct wl_resource *r = wl_resource_create(client, &wl_subcompositor_interface, v, id);
    if (r) wl_resource_set_implementation(r, &subcomp_impl, data, NULL);
}

static void region_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void region_handle_add(struct wl_client *client, struct wl_resource *r,
                              int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static void region_handle_subtract(struct wl_client *client, struct wl_resource *r,
                                   int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static void compositor_create_region(struct wl_client *client, struct wl_resource *cr, uint32_t id) {
    (void)cr;
    uint32_t ver = wl_resource_get_version(cr);
    if (ver > 4) ver = 4;
    struct wl_resource *rr = wl_resource_create(client, &wl_region_interface, ver, id);
    if (!rr) return;
    static const struct wl_region_interface region_impl = {
        .destroy = region_handle_destroy,
        .add = region_handle_add,
        .subtract = region_handle_subtract,
    };
    wl_resource_set_implementation(rr, &region_impl, NULL, NULL);
}

static const struct wl_compositor_interface compositor_impl = {
    .create_surface = compositor_create_surface,
    .create_region = compositor_create_region,
};

static void compositor_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version < TESSERA_COMPOSITOR_VERSION ? version : TESSERA_COMPOSITOR_VERSION;
    struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &compositor_impl, data, NULL);
}

/* ---------------- wl_output ---------------- */

static void output_release(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct wl_output_interface output_impl = { .release = output_release };

static void output_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *srv = (ts_server *)data;
    uint32_t v = version < TESSERA_OUTPUT_VERSION ? version : TESSERA_OUTPUT_VERSION;
    struct wl_resource *r = wl_resource_create(client, &wl_output_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &output_impl, NULL, NULL);
    wl_output_send_geometry(r, 0, 0, 340, 190, WL_OUTPUT_SUBPIXEL_UNKNOWN, "tessera", "virtual", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, 1280, 720, 60000);
    if (v >= 2) wl_output_send_scale(r, 1);
    wl_output_send_done(r);
    if (srv && !srv->output_resource) srv->output_resource = r;
}

/* ---------------- SHM pixel copy ---------------- */

int ts_surface_copy_shm_pixels(ts_server *s, uint64_t surface_id,
                               uint32_t *out_pixels, size_t out_cap,
                               int32_t *out_w, int32_t *out_h, uint32_t *out_format) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || !sc->current_buffer) return -1;
    struct wl_shm_buffer *shmb = wl_shm_buffer_get(sc->current_buffer);
    if (!shmb) return -2;
    uint32_t fmt = wl_shm_buffer_get_format(shmb);
    if (fmt != WL_SHM_FORMAT_ARGB8888 && fmt != WL_SHM_FORMAT_XRGB8888) return -3;

    wl_shm_buffer_begin_access(shmb);
    int32_t w = wl_shm_buffer_get_width(shmb);
    int32_t h = wl_shm_buffer_get_height(shmb);
    int32_t stride = wl_shm_buffer_get_stride(shmb);
    void *data = wl_shm_buffer_get_data(shmb);
    int ok = -4;
    if (data && w > 0 && h > 0 && stride >= w * 4) {
        size_t need = (size_t)stride * (size_t)h;
        int32_t scale = sc->current_scale > 0 ? sc->current_scale : 1;
        if (need <= out_cap && w % scale == 0 && h % scale == 0) {
            int32_t lw = w / scale, lh = h / scale;
            const uint8_t *src_bytes = (const uint8_t *)data;
            if (scale == 1) {
                for (int32_t y = 0; y < lh; y++) {
                    memcpy(out_pixels + (size_t)y * lw, src_bytes + (size_t)y * stride, (size_t)w * 4);
                }
            } else {
                for (int32_t y = 0; y < lh; y++) {
                    const uint32_t *row = (const uint32_t *)(src_bytes + (size_t)(y * scale) * stride);
                    for (int32_t x = 0; x < lw; x++) {
                        out_pixels[(size_t)y * lw + x] = row[(size_t)x * scale];
                    }
                }
            }
            *out_w = lw;
            *out_h = lh;
            if (out_format) *out_format = fmt;
            ok = 0;
        }
    }
    wl_shm_buffer_end_access(shmb);
    if (ok == 0) {
        wl_buffer_send_release(sc->current_buffer);
        sc->current_buffer = NULL;
    }
    return ok;
}

void ts_surface_finish_frame(ts_server *s, uint64_t surface_id) {
    (void)s; (void)surface_id;
}

/* ---------------- Seat / keyboard / pointer ---------------- */

static void kb_handle_release(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}
static const struct wl_keyboard_interface kb_impl = { .release = kb_handle_release };

static void ptr_handle_set_cursor(struct wl_client *client, struct wl_resource *r,
                                  uint32_t serial, struct wl_resource *surface, int32_t hx, int32_t hy) {
    (void)client; (void)r; (void)serial; (void)hx; (void)hy;
    ts_server *srv = g_active_server;
    if (surface && srv) {
        ts_surface_ctx *sc = ts_server_find_surface_by_wl(srv, surface);
        if (sc && sc->role == 0) sc->role = 3;
    }
}
static void ptr_handle_release(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}
static const struct wl_pointer_interface ptr_impl = {
    .set_cursor = ptr_handle_set_cursor,
    .release = ptr_handle_release,
};

struct res_listener_wrap { struct wl_listener l; struct seat_client *sc; };

static void ptr_res_destroy(struct wl_listener *l, void *data) {
    struct res_listener_wrap *w = wl_container_of(l, w, l);
    (void)data;
    if (w->sc) w->sc->pointer = NULL;
    free(w);
}
static void kb_res_destroy(struct wl_listener *l, void *data) {
    struct res_listener_wrap *w = wl_container_of(l, w, l);
    (void)data;
    if (w->sc) w->sc->keyboard = NULL;
    free(w);
}

static void seat_get_pointer(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    struct seat_client *ksc = (struct seat_client *)wl_resource_get_user_data(r);
    if (!ksc || ksc->pointer) {
        wl_client_post_implementation_error(client, "pointer already bound on this seat binding");
        return;
    }
    struct wl_resource *pr = wl_resource_create(client, &wl_pointer_interface, wl_resource_get_version(r), id);
    if (!pr) return;
    struct res_listener_wrap *pw = calloc(1, sizeof(*pw));
    if (!pw) { wl_resource_destroy(pr); return; }
    pw->sc = ksc;
    pw->l.notify = ptr_res_destroy;
    wl_resource_set_implementation(pr, &ptr_impl, ksc, NULL);
    wl_resource_add_destroy_listener(pr, &pw->l);
    ksc->pointer = pr;
}

static void seat_get_keyboard(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    struct seat_client *ksc = (struct seat_client *)wl_resource_get_user_data(r);
    if (!ksc || ksc->keyboard) {
        wl_client_post_implementation_error(client, "keyboard already bound on this seat binding");
        return;
    }
    struct wl_resource *kr = wl_resource_create(client, &wl_keyboard_interface, wl_resource_get_version(r), id);
    if (!kr) return;
    struct res_listener_wrap *kw = calloc(1, sizeof(*kw));
    if (!kw) { wl_resource_destroy(kr); return; }
    kw->sc = ksc;
    kw->l.notify = kb_res_destroy;
    wl_resource_set_implementation(kr, &kb_impl, ksc, NULL);
    wl_resource_add_destroy_listener(kr, &kw->l);
    ksc->keyboard = kr;
    wl_keyboard_send_keymap(kr, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, ksc->server->keymap_fd, (uint32_t)ksc->server->keymap_size);
    if (wl_resource_get_version(kr) >= 4) {
        wl_keyboard_send_repeat_info(kr, 30, 400);
    }
}

static void seat_get_touch(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    (void)client; (void)r; (void)id;
}

static void seat_release(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct wl_seat_interface seat_impl = {
    .get_pointer = seat_get_pointer,
    .get_keyboard = seat_get_keyboard,
    .get_touch = seat_get_touch,
    .release = seat_release,
};

static void seat_client_destroyed(struct wl_listener *l, void *data) {
    (void)data;
    struct seat_client *ksc = wl_container_of(l, ksc, destroy_listener);
    wl_list_remove(&ksc->link);
    wl_list_remove(&ksc->destroy_listener.link);
    free(ksc);
}

static void seat_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *srv = (ts_server *)data;
    uint32_t v = version < TESSERA_SEAT_VERSION ? version : TESSERA_SEAT_VERSION;
    struct wl_resource *r = wl_resource_create(client, &wl_seat_interface, v, id);
    if (!r) return;
    struct seat_client *ksc = calloc(1, sizeof(*ksc));
    if (!ksc) { wl_resource_destroy(r); return; }
    ksc->server = srv;
    wl_resource_set_implementation(r, &seat_impl, ksc, NULL);
    ksc->destroy_listener.notify = seat_client_destroyed;
    wl_resource_add_destroy_listener(r, &ksc->destroy_listener);
    wl_list_init(&ksc->link);
    wl_list_insert(&srv->seat_clients, &ksc->link);

    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_KEYBOARD | WL_SEAT_CAPABILITY_POINTER);
    if (v >= 2) wl_seat_send_name(r, "seat0");
}

void ts_keyboard_set_focus(ts_server *s, uint64_t surface_id) {
    if (!s || s->kb_focus_id == surface_id) return;
    uint64_t prev_id = s->kb_focus_id;
    s->kb_focus_id = surface_id;

    struct seat_client *ksc;
    if (prev_id) {
        ts_surface_ctx *psc = ts_server_find_surface(s, prev_id);
        if (psc && psc->wl_res) {
            wl_list_for_each(ksc, &s->seat_clients, link) {
                if (ksc->keyboard && wl_resource_get_client(ksc->keyboard) == wl_resource_get_client(psc->wl_res)) {
                    uint32_t serial = wl_display_next_serial(s->display);
                    wl_keyboard_send_leave(ksc->keyboard, serial, psc->wl_res);
                }
            }
        }
    }
    if (surface_id) {
        ts_surface_ctx *nsc = ts_server_find_surface(s, surface_id);
        if (nsc && nsc->wl_res) {
            wl_list_for_each(ksc, &s->seat_clients, link) {
                if (ksc->keyboard && wl_resource_get_client(ksc->keyboard) == wl_resource_get_client(nsc->wl_res)) {
                    struct wl_array keys;
                    wl_array_init(&keys);
                    uint32_t serial = wl_display_next_serial(s->display);
                    wl_keyboard_send_enter(ksc->keyboard, serial, nsc->wl_res, &keys);
                    wl_array_release(&keys);
                    wl_keyboard_send_modifiers(ksc->keyboard, wl_display_next_serial(s->display),
                                               s->mods_depressed, s->mods_latched, s->mods_locked, s->mods_group);
                }
            }
        }
    }
    ts_server_flush_clients(s);
}

void ts_keyboard_clear_focus(ts_server *s) {
    ts_keyboard_set_focus(s, 0);
}

void ts_keyboard_send_key(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms) {
    if (!s || !s->kb_focus_id) return;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->kb_focus_id);
    if (!sc || !sc->wl_res) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->keyboard && wl_resource_get_client(ksc->keyboard) == wl_resource_get_client(sc->wl_res)) {
            wl_keyboard_send_key(ksc->keyboard, wl_display_next_serial(s->display), time_ms, key, state);
        }
    }
    ts_server_flush_clients(s);
}

void ts_keyboard_send_modifiers(ts_server *s, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    if (!s) return;
    s->mods_depressed = depressed;
    s->mods_latched = latched;
    s->mods_locked = locked;
    s->mods_group = group;
    if (!s->kb_focus_id) return;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->kb_focus_id);
    if (!sc || !sc->wl_res) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->keyboard && wl_resource_get_client(ksc->keyboard) == wl_resource_get_client(sc->wl_res)) {
            wl_keyboard_send_modifiers(ksc->keyboard, wl_display_next_serial(s->display),
                                       depressed, latched, locked, group);
        }
    }
}

void ts_pointer_send_motion(ts_server *s, uint64_t surface_id, int32_t screen_x, int32_t screen_y, int32_t surf_x, int32_t surf_y, uint32_t time_ms) {
    if (!s) return;
    s->ptr_last_screen_x = screen_x;
    s->ptr_last_screen_y = screen_y;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (!ksc->pointer) continue;
        struct wl_client *kc = wl_resource_get_client(ksc->pointer);
        uint32_t ver = wl_resource_get_version(ksc->pointer);
        if (s->ptr_focus_id && s->ptr_focus_id != surface_id) {
            ts_surface_ctx *old = ts_server_find_surface(s, s->ptr_focus_id);
            if (old && old->wl_res && wl_resource_get_client(old->wl_res) == kc) {
                wl_pointer_send_leave(ksc->pointer, wl_display_next_serial(s->display), old->wl_res);
            }
            s->ptr_focus_id = 0;
        }
        if (surface_id) {
            ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
            if (!sc || !sc->wl_res || wl_resource_get_client(sc->wl_res) != kc) continue;
            if (s->ptr_focus_id != surface_id) {
                wl_pointer_send_enter(ksc->pointer, wl_display_next_serial(s->display), sc->wl_res,
                                      wl_fixed_from_int(surf_x), wl_fixed_from_int(surf_y));
                s->ptr_focus_id = surface_id;
            } else {
                wl_pointer_send_motion(ksc->pointer, time_ms, wl_fixed_from_int(surf_x), wl_fixed_from_int(surf_y));
            }
        }
        if (ver >= 5) wl_pointer_send_frame(ksc->pointer);
    }
    ts_server_flush_clients(s);
}

void ts_pointer_send_button(ts_server *s, uint32_t button, uint32_t state, uint32_t time_ms) {
    if (!s || !s->ptr_focus_id) return;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->ptr_focus_id);
    if (!sc || !sc->wl_res) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->pointer && wl_resource_get_client(ksc->pointer) == wl_resource_get_client(sc->wl_res)) {
            wl_pointer_send_button(ksc->pointer, wl_display_next_serial(s->display), time_ms, button, state);
        }
    }
    ts_server_flush_clients(s);
}

void ts_pointer_send_axis(ts_server *s, uint32_t axis, int32_t value_fixed, uint32_t time_ms) {
    if (!s || !s->ptr_focus_id) return;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->ptr_focus_id);
    if (!sc || !sc->wl_res) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->pointer && wl_resource_get_client(ksc->pointer) == wl_resource_get_client(sc->wl_res)) {
            uint32_t ver = wl_resource_get_version(ksc->pointer);
            wl_pointer_send_axis(ksc->pointer, time_ms, axis, value_fixed);
            if (ver >= 5) wl_pointer_send_frame(ksc->pointer);
        }
    }
    ts_server_flush_clients(s);
}

void ts_pointer_send_frame(ts_server *s) {
    if (!s) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->pointer && wl_resource_get_version(ksc->pointer) >= 5) wl_pointer_send_frame(ksc->pointer);
    }
    ts_server_flush_clients(s);
}

/* ---------------- Event sources / loop ---------------- */

void *ts_server_add_fd_listener(ts_server *s, int fd, uint32_t mask,
                                int (*cb)(int fd, uint32_t mask, void *data), void *data) {
    return wl_event_loop_add_fd(s->loop, fd, mask, cb, data);
}
void ts_server_update_fd_listener(ts_server *s, void *source, uint32_t mask) {
    wl_event_source_fd_update(source, mask);
}
void ts_server_remove_fd_listener(ts_server *s, void *source) {
    (void)s;
    if (source) wl_event_source_remove(source);
}
void *ts_server_add_idle_callback(ts_server *s, void (*cb)(void *data), void *data) {
    return wl_event_loop_add_idle(s->loop, cb, data);
}
void ts_server_remove_event_source(ts_server *s, void *source) {
    (void)s;
    if (source) wl_event_source_remove(source);
}
void ts_server_dispatch_idle(ts_server *s) {
    if (s) wl_event_loop_dispatch_idle(s->loop);
}

struct timer_repeat {
    uint32_t interval_ms;
    int (*cb)(void *data);
    void *data;
    struct wl_event_source *src;
};

static int timer_repeat_cb(void *data) {
    struct timer_repeat *tr = (struct timer_repeat *)data;
    int res = tr->cb(tr->data);
    if (res == 0) wl_event_source_timer_update(tr->src, (int32_t)tr->interval_ms);
    return 0;
}

void ts_server_add_timer(ts_server *s, uint32_t interval_ms, int (*cb)(void *data), void *data) {
    if (!s) return;
    struct timer_repeat *tr = calloc(1, sizeof(*tr));
    if (!tr) return;
    tr->interval_ms = interval_ms;
    tr->cb = cb;
    tr->data = data;
    tr->src = wl_event_loop_add_timer(s->loop, timer_repeat_cb, tr);
    if (tr->src) wl_event_source_timer_update(tr->src, (int32_t)interval_ms);
}

void ts_server_add_external_fd(ts_server *s, int fd, uint32_t mask, int (*cb)(int, uint32_t, void *), void *data) {
    if (!s) return;
    wl_event_loop_add_fd(s->loop, fd, mask, cb, data);
}

static int handle_signal(int signal_number, void *data) {
    (void)signal_number;
    ts_server *s = (ts_server *)data;
    g_quit = 1;
    if (s) wl_display_terminate(s->display);
    return 0;
}

static int init_xkb_keymap(ts_server *s) {
    s->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!s->xkb_ctx) return -1;
    struct xkb_rule_names names = {0};
    s->xkb_keymap = xkb_keymap_new_from_names(s->xkb_ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!s->xkb_keymap) return -2;
    char *keymap_str = xkb_keymap_get_as_string(s->xkb_keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!keymap_str) return -3;
    size_t len = strlen(keymap_str) + 1;
    int fd = memfd_create("tessera-keymap", MFD_CLOEXEC);
    if (fd < 0 || write(fd, keymap_str, len) != (ssize_t)len) {
        if (fd >= 0) close(fd);
        free(keymap_str);
        return -4;
    }
    free(keymap_str);
    s->keymap_fd = fd;
    s->keymap_size = len;
    return 0;
}

ts_server *ts_server_create(const char *socket_name, char *out_socket, size_t out_cap) {
    struct wl_display *display = wl_display_create();
    if (!display) return NULL;

    ts_server *s = calloc(1, sizeof(*s));
    if (!s) {
        wl_display_destroy(display);
        return NULL;
    }
    s->display = display;
    s->loop = wl_display_get_event_loop(display);
    wl_list_init(&s->surfaces);
    wl_list_init(&s->seat_clients);

    const char *sock = NULL;
    if (socket_name && socket_name[0]) {
        if (wl_display_add_socket(display, socket_name) != 0) sock = NULL;
        else sock = socket_name;
    } else {
        sock = wl_display_add_socket_auto(display);
    }
    if (!sock) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }
    if (out_socket && out_cap > 0) {
        snprintf(out_socket, out_cap, "%s", sock);
    }

    if (wl_display_init_shm(display) != 0 || init_xkb_keymap(s) != 0) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }

    s->g_compositor = wl_global_create(display, &wl_compositor_interface, TESSERA_COMPOSITOR_VERSION, s, compositor_bind);
    s->g_output = wl_global_create(display, &wl_output_interface, TESSERA_OUTPUT_VERSION, s, output_bind);
    s->g_seat = wl_global_create(display, &wl_seat_interface, TESSERA_SEAT_VERSION, s, seat_bind);
    s->g_subcompositor = wl_global_create(display, &wl_subcompositor_interface, 1, s, subcomp_bind);
    s->g_data_device_mgr = wl_global_create(display, &wl_data_device_manager_interface, 3, s, ddm_bind);
    if (!s->g_compositor || !s->g_output || !s->g_seat || !s->g_subcompositor || !s->g_data_device_mgr) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }
    g_active_server = s;

    if (ts_xdg_init(s) != 0) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }

    wl_event_loop_add_signal(s->loop, SIGINT, handle_signal, s);
    wl_event_loop_add_signal(s->loop, SIGTERM, handle_signal, s);
    wl_event_loop_add_signal(s->loop, SIGHUP, handle_signal, s);
    (void)g_quit;
    return s;
}

void ts_server_set_hooks(ts_server *s, const ts_surface_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->hooks = *hooks;
    s->user = user;
}

void ts_server_set_xdg_hooks(ts_server *s, const ts_xdg_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->xdg_hooks = *hooks;
    s->xdg_user = user;
}

static int stop_wakeup_timer_cb(void *data) {
    (void)data;
    g_quit = 1;
    return 0;
}

void ts_server_run_loop(ts_server *s) {
    if (!s) return;
    /* Drive the server event loop directly without holding wl_display's internal lock,
       so parent-display clients (EGL / nested connection) in the same process never contend. */
    while (!g_quit) {
        if (wl_event_loop_dispatch(s->loop, -1) < 0) break;
        wl_display_flush_clients(s->display);
    }
    wl_display_flush_clients(s->display);
}

void ts_server_stop(ts_server *s) {
    if (!s) return;
    g_quit = 1;
    wl_display_terminate(s->display);
    /* Force an immediate wakeup of wl_event_loop_dispatch so the loop exits promptly. */
    struct wl_event_source *wake = wl_event_loop_add_timer(s->loop, stop_wakeup_timer_cb, NULL);
    if (wake) wl_event_source_timer_update(wake, 1);
}

void ts_server_request_redraw(ts_server *s) {
    (void)s;
}

void *ts_server_get_xkb_context(ts_server *s) { return s ? s->xkb_ctx : NULL; }
void *ts_server_get_xkb_keymap(ts_server *s) { return s ? s->xkb_keymap : NULL; }

void ts_server_destroy(ts_server *s) {
    if (!s) return;
    wl_display_destroy_clients(s->display);
    wl_display_destroy(s->display);
    if (s->keymap_fd >= 0) close(s->keymap_fd);
    if (s->xkb_keymap) xkb_keymap_unref(s->xkb_keymap);
    if (s->xkb_ctx) xkb_context_unref(s->xkb_ctx);
    free(s);
}
