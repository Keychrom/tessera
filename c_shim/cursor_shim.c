/* M7: wl_pointer cursor surface role & compositor-side cursor tracking. */
#define _GNU_SOURCE
#include "shim_internal.h"

void ts_cursor_set_change_cb(ts_server *s,
                             void (*cb)(void *user, uint64_t cursor_surface_id, int32_t hx, int32_t hy),
                             void *user) {
    if (!s) return;
    s->cursor_change_cb = cb;
    s->cursor_change_user = user;
}

void ts_cursor_handle_set_cursor(struct wl_client *client, struct wl_resource *r,
                                 uint32_t serial, struct wl_resource *surface,
                                 int32_t hx, int32_t hy) {
    (void)serial; /* serial of wl_pointer.enter; accepted loosely for client compatibility */
    if (!client || !r) return;
    struct seat_client *ksc = (struct seat_client *)wl_resource_get_user_data(r);
    ts_server *srv = (ksc && ksc->server) ? ksc->server : NULL;
    if (!srv) return;

    if (surface) {
        if (wl_resource_get_client(surface) != client) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "cursor surface belongs to another client");
            return;
        }
        ts_surface_ctx *sc = ts_server_find_surface_by_wl(srv, surface);
        if (!sc || !sc->wl_res) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "cursor surface is not tracked");
            return;
        }
        /* A surface role cannot change once assigned. Only a brand-new wl_surface
           (role 0) or an existing cursor surface (TS_ROLE_CURSOR) is legal. */
        if (sc->role != 0 && sc->role != TS_ROLE_CURSOR) {
            wl_resource_post_error(sc->wl_res, WL_SURFACE_ERROR_INVALID_SIZE,
                                   "wl_pointer.set_cursor on a surface that already has a different role");
            return;
        }
        sc->role = TS_ROLE_CURSOR;
        sc->sub_parent = NULL;
    }

    srv->cursor_surface_id = surface ? ts_server_find_surface_by_wl(srv, surface)->id : 0;
    srv->cursor_owner_client = surface ? client : NULL;
    srv->cursor_hx = hx;
    srv->cursor_hy = hy;
    srv->cursor_set_total++;

    if (srv->cursor_change_cb) {
        srv->cursor_change_cb(srv->cursor_change_user, srv->cursor_surface_id, hx, hy);
    }
    ts_server_flush_clients(srv);
}

uint64_t ts_cursor_get_state(ts_server *s, int32_t *out_hx, int32_t *out_hy) {
    if (!s) return 0;
    /* Clear stale id if the cursor surface was already destroyed. */
    if (s->cursor_surface_id && !ts_server_find_surface(s, s->cursor_surface_id)) {
        s->cursor_surface_id = 0;
        s->cursor_owner_client = NULL;
    }
    if (out_hx) *out_hx = s->cursor_hx;
    if (out_hy) *out_hy = s->cursor_hy;
    return s->cursor_surface_id;
}

int ts_cursor_set_count(ts_server *s) { return s ? s->cursor_set_total : 0; }

int ts_surface_role(ts_server *s, uint64_t surface_id) {
    if (!s) return -1;
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    return sc ? sc->role : -1;
}
