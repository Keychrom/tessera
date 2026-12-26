#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "presentation-time-server-protocol.h"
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

struct ts_buf_tracker {
    ts_surface_ctx *sc;
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    struct wl_list link;
};

static void clear_buf_refs(ts_surface_ctx *sc, struct wl_resource *buf) {
    if (sc->pending_buffer == buf) {
        sc->pending_buffer = NULL;
        sc->attached_pending = 0;
        if (!sc->staged_buffer) sc->has_buffer = 0;
    }
    if (sc->staged_buffer == buf) {
        sc->staged_buffer = NULL;
        sc->sub_staged = 0;
    }
    if (sc->current_buffer == buf) {
        sc->current_buffer = NULL;
        sc->current_w = 0;
        sc->current_h = 0;
    }
}

static void tracked_buffer_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct ts_buf_tracker *t = wl_container_of(l, t, destroy_listener);
    if (t->sc) clear_buf_refs(t->sc, t->res);
    wl_list_remove(&t->link);
    free(t);
}

static void track_buffer(ts_surface_ctx *sc, struct wl_resource *buf) {
    if (!sc || !buf) return;
    struct ts_buf_tracker *it;
    wl_list_for_each(it, &sc->buf_trackers, link) {
        if (it->res == buf) return;
    }
    struct ts_buf_tracker *t = calloc(1, sizeof(*t));
    if (!t) return;
    t->sc = sc;
    t->res = buf;
    t->destroy_listener.notify = tracked_buffer_destroy;
    wl_resource_add_destroy_listener(buf, &t->destroy_listener);
    wl_list_insert(&sc->buf_trackers, &t->link);
}

static void release_buffer_ref(struct wl_resource **slot, struct wl_resource *other) {
    if (*slot && *slot != other) wl_buffer_send_release(*slot);
    *slot = NULL;
}

static void release_all_trackers(ts_surface_ctx *sc) {
    while (!wl_list_empty(&sc->buf_trackers)) {
        struct ts_buf_tracker *t = wl_container_of(sc->buf_trackers.next, t, link);
        wl_list_remove(&t->destroy_listener.link);
        wl_list_remove(&t->link);
        free(t);
    }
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
    sc->attached_pending = 1;
    sc->pending_buffer = buffer;
    if (buffer) track_buffer(sc, buffer);
    sc->has_buffer = buffer != NULL;
    if (buffer) {
        struct wl_shm_buffer *shmb = wl_shm_buffer_get(buffer);
        int32_t w = 0, h = 0;
        if (shmb) {
            w = wl_shm_buffer_get_width(shmb);
            h = wl_shm_buffer_get_height(shmb);
        } else if (ts_dmabuf_is_buffer(buffer)) {
            if (!ts_dmabuf_buffer_size(buffer, &w, &h)) {
                wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "invalid dmabuf buffer");
                return;
            }
        } else {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "unsupported non-SHM buffer");
            return;
        }
        if (w <= 0 || h <= 0 || w > TESSERA_MAX_SURFACE_DIM || h > TESSERA_MAX_SURFACE_DIM) {
            wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SIZE, "invalid buffer size %dx%d", w, h);
            return;
        }
        int32_t scale = sc->pending_scale > 0 ? sc->pending_scale : 1;
        /* Default logical size from integer buffer_scale; commit recomputes exact
           size including wp_viewport crop/destination state. */
        sc->pending_w = (scale > 1 && w % scale == 0) ? w / scale : w;
        sc->pending_h = (scale > 1 && h % scale == 0) ? h / scale : h;
    } else {
        sc->pending_w = 0;
        sc->pending_h = 0;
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

    if (ts_viewporter_on_commit(sc) != 0) {
        surface_release_pending(sc);
        sc->has_buffer = 0;
        sc->attached_pending = 0;
        ts_flush_frame_callbacks(sc);
        ts_server_flush_clients(sc->server);
        return;
    }

    int had_attach = sc->attached_pending;
    sc->attached_pending = 0;

    if (sc->role == 3) {
        ts_subsurface_on_surface_commit(sc);
        return;
    }

    /* Session lock surface (role 7): validate protocol invariants before promoting buffer. */
    if (sc->role == TS_ROLE_LOCK) {
        if (ts_session_lock_on_surface_commit(sc)) {
            ts_flush_frame_callbacks(sc);
            ts_server_flush_clients(sc->server);
            return;
        }
    }

    /* IME input popup (5), cursor (6), session lock (7), DND icon (8): plain wl_surface buffer, compositor-positioned. */
    if (sc->role == 5 || sc->role == TS_ROLE_CURSOR || sc->role == TS_ROLE_LOCK || sc->role == TS_ROLE_DND_ICON) {
        if (had_attach) {
            surface_release_current(sc);
            sc->current_buffer = sc->pending_buffer;
            sc->pending_buffer = NULL;
            sc->current_w = sc->has_buffer ? sc->pending_w : 0;
            sc->current_h = sc->has_buffer ? sc->pending_h : 0;
            sc->current_scale = sc->pending_scale;
            if (sc->current_buffer && sc->current_w > 0 && sc->current_h > 0) {
                sc->content_present = 1;
                if (sc->current_buffer) ts_buffer_pixel_dims(sc->current_buffer, &sc->base_buf_w, &sc->base_buf_h);
            } else {
                sc->content_present = 0;
                sc->base_buf_w = 0;
                sc->base_buf_h = 0;
            }
        } else {
            if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
            sc->pending_buffer = NULL;
            sc->current_w = sc->pending_w;
            sc->current_h = sc->pending_h;
        }
        int has_buf5 = sc->content_present;
        sc->has_buffer = 0;
        if (sc->server->hooks.on_surface_committed) {
            sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->current_w, sc->current_h, has_buf5);
        }
        sc->frame_cb_deferred = 1;
        ts_presentation_on_commit(sc, has_buf5);
        if (sc->role == TS_ROLE_LOCK) {
            ts_session_lock_after_commit(sc);
        }
        return;
    }

    /* Layer-shell initial commit gate: send first configure before accepting a buffer. */
    if (ts_layer_on_surface_commit(sc)) {
        ts_server_flush_clients(sc->server);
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

    if (had_attach) {
        surface_release_current(sc);
        sc->current_buffer = sc->pending_buffer;
        sc->pending_buffer = NULL;
        sc->current_w = sc->has_buffer ? sc->pending_w : 0;
        sc->current_h = sc->has_buffer ? sc->pending_h : 0;
        sc->current_scale = sc->pending_scale;
        if (sc->current_buffer && sc->current_w > 0 && sc->current_h > 0) {
            sc->content_present = 1;
            ts_buffer_pixel_dims(sc->current_buffer, &sc->base_buf_w, &sc->base_buf_h);
        } else {
            sc->content_present = 0;
            sc->base_buf_w = 0;
            sc->base_buf_h = 0;
        }
    } else {
        if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
        sc->pending_buffer = NULL;
        sc->current_w = sc->pending_w;
        sc->current_h = sc->pending_h;
    }
    int has_buf = sc->content_present;
    sc->has_buffer = 0;

    ts_presentation_on_commit(sc, has_buf);
    ts_subsurface_on_parent_commit(sc);
    if (sc->server->hooks.on_surface_committed) {
        sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->current_w, sc->current_h, has_buf);
    }
    sc->frame_cb_deferred = 1;
}

/* Called by the compositor after presenting a frame: complete frame callbacks
   for every surface whose buffer was committed since the previous frame.
   This prevents clients (GTK/Waybar/Qt) from reusing and overwriting an SHM
   buffer before the compositor has uploaded its current contents. */
void ts_server_complete_frame_callbacks(ts_server *s) {
    if (!s) return;
    ts_surface_ctx *sc;
    int any = 0;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (sc->frame_cb_deferred) {
            sc->frame_cb_deferred = 0;
            ts_flush_frame_callbacks(sc);
            any = 1;
        }
    }
    if (any) wl_display_flush_clients(s->display);
    ts_session_lock_after_present(s);
    ts_presentation_after_present(s);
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
    (void)client;
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (!sc) return;
    sc->icon_dx = dx;
    sc->icon_dy = dy;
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

    ts_presentation_on_surface_destroyed(sc);
    ts_scale_on_surface_destroyed(sc);
    ts_viewporter_on_surface_destroyed(sc);
    ts_session_lock_on_surface_destroyed(sc);
    ts_dnd_on_surface_destroyed(sc);
    ts_xdg_on_surface_destroyed(sc);
    ts_layer_shell_on_surface_destroyed(sc);
    ts_ime_on_surface_destroyed(sc);
    ts_subsurface_on_surface_destroyed(sc);
    if (srv->sub_hooks.on_subsurface_destroyed) {
        /* Safe cleanup for any Odin-side subsurface table entry */
        srv->sub_hooks.on_subsurface_destroyed(srv->sub_user, sid);
    }

    if (srv->kb_focus_id == sid) {
        /* Route through ts_keyboard_set_focus so IME gets deactivate + text_input leave */
        srv->kb_focus_id = 0; /* prevent re-entry from ts_keyboard_set_focus guard */
        ts_data_device_on_keyboard_focus(srv, NULL);
        ts_ime_on_keyboard_focus(srv, sid, 0);
        ts_server_flush_clients(srv);
    }
    if (srv->ptr_focus_id == sid) {
        srv->ptr_focus_id = 0;
    }
    if (srv->cursor_surface_id == sid) {
        srv->cursor_surface_id = 0;
        srv->cursor_owner_client = NULL;
    }
    if (srv->hooks.on_surface_destroyed) {
        srv->hooks.on_surface_destroyed(srv->user, sid);
    }

    surface_release_pending(sc);
    surface_release_current(sc);
    ts_flush_frame_callbacks(sc);
    free(sc->frame_cbs);
    release_all_trackers(sc);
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
    wl_list_init(&sc->present_fbs);
    wl_list_init(&sc->present_inflight);
    wl_list_init(&sc->buf_trackers);
    wl_list_insert(&srv->surfaces, &sc->link);

    wl_resource_set_implementation(sr, &surface_impl, sc, NULL);
    sc->destroy_listener.notify = surface_on_destroy;
    wl_resource_add_destroy_listener(sr, &sc->destroy_listener);

    /* Role is unknown at wl_surface_create time; Odin window list is notified on role creation
       or first mapped commit. Keep on_surface_created for compatibility only on xdg_toplevel role creation. */
}

/* wl_subcompositor / wl_subsurface is implemented in subsurface_shim.c */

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

struct ts_output_entry {
    struct wl_list link;
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    ts_server *srv;
};

void ts_server_send_presentation_sync_outputs(ts_server *s, struct wl_resource *fb_res) {
    if (!s || !fb_res) return;
    struct wl_client *fc = wl_resource_get_client(fb_res);
    struct ts_output_entry *oe;
    wl_list_for_each(oe, &s->output_resources, link) {
        if (oe->res && wl_resource_get_client(oe->res) == fc) {
            wp_presentation_feedback_send_sync_output(fb_res, oe->res);
        }
    }
}

static void output_entry_gone(struct wl_listener *l, void *data) {
    (void)data;
    struct ts_output_entry *oe = wl_container_of(l, oe, destroy_listener);
    wl_list_remove(&oe->link);
    free(oe);
}


static const struct wl_output_interface output_impl = { .release = output_release };

static void send_output_props(ts_server *srv, struct wl_resource *r, uint32_t v) {
    int32_t w = srv->out_w > 0 ? srv->out_w : 1280;
    int32_t h = srv->out_h > 0 ? srv->out_h : 720;
    int32_t scale = (srv && srv->output_scale > 0) ? srv->output_scale : 1;
    int32_t mhz = (srv && srv->output_refresh_mhz > 0) ? (int32_t)srv->output_refresh_mhz : 60000;
    /* wl_output.mode carries buffer/physical pixel dimensions (logical size * scale). */
    wl_output_send_geometry(r, 0, 0, 340, 190, WL_OUTPUT_SUBPIXEL_UNKNOWN, "tessera", "output", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, w * scale, h * scale, mhz);
    if (v >= 2) wl_output_send_scale(r, scale);
    if (v >= 4) wl_output_send_name(r, "tessera-0");
    wl_output_send_done(r);
}

void ts_server_set_output_scale(ts_server *s, int32_t output_scale_int, uint32_t preferred_frac_120) {
    if (!s) return;
    s->output_scale = output_scale_int > 0 ? output_scale_int : 1;
    s->preferred_frac_120 = preferred_frac_120 > 0 ? preferred_frac_120 : (uint32_t)(s->output_scale * 120);
    ts_scale_broadcast_preferred(s, s->preferred_frac_120);
    struct ts_output_entry *oe;
    wl_list_for_each(oe, &s->output_resources, link) {
        if (oe->res) send_output_props(s, oe->res, wl_resource_get_version(oe->res));
    }
    ts_server_flush_clients(s);
}

void ts_server_set_refresh_mhz(ts_server *s, uint32_t refresh_mhz) {
    if (!s || refresh_mhz < 1000 || refresh_mhz > 2000000) return;
    s->output_refresh_mhz = refresh_mhz;
    s->refresh_ns = (1000000000000ULL + refresh_mhz / 2) / refresh_mhz;
    struct ts_output_entry *oe;
    wl_list_for_each(oe, &s->output_resources, link) {
        if (oe->res) send_output_props(s, oe->res, wl_resource_get_version(oe->res));
    }
    ts_server_flush_clients(s);
}

void ts_server_set_refresh_ns_estimate(ts_server *s, uint64_t refresh_ns) {
    if (!s || refresh_ns == 0) return;
    s->refresh_ns = refresh_ns;
}

uint64_t ts_server_get_refresh_ns(ts_server *s) {
    return s ? s->refresh_ns : 16666667ULL;
}

void ts_server_notify_vblank_ns(ts_server *s, uint64_t vblank_ns) {
    if (s) s->last_vblank_ns = vblank_ns;
}

void ts_server_set_output_size(ts_server *s, int32_t w, int32_t h) {
    if (!s || w <= 0 || h <= 0) return;
    s->out_w = w;
    s->out_h = h;
    struct ts_output_entry *oe;
    wl_list_for_each(oe, &s->output_resources, link) {
        send_output_props(s, oe->res, wl_resource_get_version(oe->res));
    }
    ts_server_flush_clients(s);
}

static void output_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *srv = (ts_server *)data;
    uint32_t v = version < TESSERA_OUTPUT_VERSION ? version : TESSERA_OUTPUT_VERSION;
    struct wl_resource *r = wl_resource_create(client, &wl_output_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &output_impl, NULL, NULL);
    struct ts_output_entry *oe = calloc(1, sizeof(*oe));
    if (oe) {
        oe->res = r;
        oe->srv = srv;
        oe->destroy_listener.notify = output_entry_gone;
        wl_resource_add_destroy_listener(r, &oe->destroy_listener);
        wl_list_insert(&srv->output_resources, &oe->link);
    }
    send_output_props(srv, r, v);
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
        /* Upload full buffer resolution as the GPU texture; logical surface size is
           applied by the compositor draw rectangle, preserving HiDPI sharpness. */
        if (need <= out_cap && w > 0 && h > 0) {
            const uint8_t *src_bytes = (const uint8_t *)data;
            for (int32_t y = 0; y < h; y++) {
                memcpy(out_pixels + (size_t)y * w, src_bytes + (size_t)y * stride, (size_t)w * 4);
            }
            *out_w = w;
            *out_h = h;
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
    ts_cursor_handle_set_cursor(client, r, serial, surface, hx, hy);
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
    ts_data_device_on_keyboard_focus(s, ts_server_find_surface(s, surface_id));
    ts_ime_on_keyboard_focus(s, prev_id, surface_id);
    ts_server_flush_clients(s);
}

void ts_keyboard_clear_focus(ts_server *s) {
    ts_keyboard_set_focus(s, 0);
}

void ts_keyboard_send_key(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms) {
    if (!s || !s->kb_focus_id) return;
    if (ts_ime_forward_key(s, key, state, time_ms)) return;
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

void ts_keyboard_send_key_direct(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms) {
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

int ts_ime_forward_modifiers(ts_server *s, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    if (!s || !s->ime_state) return 0;
    return ts_ime_is_active(s) ? 1 : 0;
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
    if (s->dnd_active) {
        ts_data_device_on_pointer_motion(s, surface_id, surf_x, surf_y, time_ms);
        return;
    }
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
    if (s->ptr_focus_id != surface_id || surface_id == 0) {
        /* Focus changed (or pointer over compositor background): drop previous client cursor
           so the fallback cursor is shown until the new focus client calls set_cursor. */
        struct wl_client *cur_c = NULL;
        if (s->ptr_focus_id) {
            ts_surface_ctx *fsc = ts_server_find_surface(s, s->ptr_focus_id);
            if (fsc && fsc->wl_res) cur_c = wl_resource_get_client(fsc->wl_res);
        }
        if (!cur_c || cur_c != s->cursor_owner_client) {
            s->cursor_surface_id = 0;
        }
    }
    ts_server_flush_clients(s);
}

void ts_pointer_send_button(ts_server *s, uint32_t button, uint32_t state, uint32_t time_ms) {
    if (!s) return;
    uint32_t bserial = wl_display_next_serial(s->display);
    if (state == 1) s->last_button_serial = bserial;
    if (s->dnd_active) {
        ts_data_device_on_pointer_button(s, button, state, time_ms);
        return;
    }
    if (!s->ptr_focus_id) return;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->ptr_focus_id);
    if (!sc || !sc->wl_res) return;
    struct seat_client *ksc;
    wl_list_for_each(ksc, &s->seat_clients, link) {
        if (ksc->pointer && wl_resource_get_client(ksc->pointer) == wl_resource_get_client(sc->wl_res)) {
            wl_pointer_send_button(ksc->pointer, bserial, time_ms, button, state);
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

static void (*g_sighup_cb)(void *data) = NULL;
static void *g_sighup_user = NULL;
void ts_server_set_sighup_callback(ts_server *s, void (*cb)(void *data), void *data) {
    (void)s;
    g_sighup_cb = cb;
    g_sighup_user = data;
}
static int handle_sighup(int signal_number, void *data) {
    (void)signal_number; (void)data;
    if (g_sighup_cb) g_sighup_cb(g_sighup_user);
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
    ts_subsurface_init(s);
    wl_list_init(&s->seat_clients);
    wl_list_init(&s->data_devices);
    wl_list_init(&s->data_sources);
    wl_list_init(&s->output_resources);
    s->out_w = 1280;
    s->out_h = 720;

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
    s->g_subcompositor = wl_global_create(display, &wl_subcompositor_interface, 1, s, ts_subcomp_bind_public);
    /* wl_data_device_manager and layer-shell / primary-selection globals are created by their shims */
    if (!s->g_compositor || !s->g_output || !s->g_seat || !s->g_subcompositor) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }
    g_active_server = s;

    s->output_scale = 1;
    s->preferred_frac_120 = 120;
    s->output_refresh_mhz = 60000;
    s->refresh_ns = 16666667ULL;
    s->last_vblank_ns = 0;
    if (ts_xdg_init(s) != 0 || ts_data_device_init(s) != 0 || ts_layer_shell_init(s) != 0 || ts_ime_init(s) != 0 || ts_xdg_output_init(s) != 0 || ts_dmabuf_init(s) != 0 || ts_activation_init(s) != 0 || ts_session_lock_init(s) != 0 || ts_presentation_init(s) != 0 || ts_scale_init(s) != 0 || ts_viewporter_init(s) != 0) {
        wl_display_destroy(display);
        free(s);
        return NULL;
    }

    wl_event_loop_add_signal(s->loop, SIGINT, handle_signal, s);
    wl_event_loop_add_signal(s->loop, SIGTERM, handle_signal, s);
    wl_event_loop_add_signal(s->loop, SIGHUP, handle_sighup, s);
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

void ts_server_set_sub_hooks(ts_server *s, const ts_sub_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->sub_hooks = *hooks;
    s->sub_user = user;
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
    ts_session_lock_cleanup(s);
    ts_activation_cleanup(s);
    wl_display_destroy_clients(s->display);
    wl_display_destroy(s->display);
    if (s->keymap_fd >= 0) close(s->keymap_fd);
    free(s->ime_state);
    if (s->xkb_keymap) xkb_keymap_unref(s->xkb_keymap);
    if (s->xkb_ctx) xkb_context_unref(s->xkb_ctx);
    free(s);
}
