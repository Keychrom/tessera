/* M8: ext_session_lock_v1 (v1) session lock shim.
 *
 * Security invariants:
 *  - Once session_lock_latched is set, normal client surfaces are never drawn
 *    and never receive keyboard/pointer focus until an explicit unlock_and_destroy.
 *  - If the lock client dies while locked, the session stays locked (solid color
 *    background or remaining lock surfaces), and a new client may take over via lock().
 *  - Keyboard input while locked goes only to TS_ROLE_LOCK surfaces and skips IME.
 */
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "ext-session-lock-server-protocol.h"

#include <stdio.h>
#include <stdlib.h>

struct ts_lock_surf_state {
    struct wl_resource *lsr;        /* ext_session_lock_surface_v1 resource */
    ts_surface_ctx *sc;             /* NULL once wl_surface is destroyed */
    uint64_t surface_id;
    uint32_t output_id;
    uint32_t cfg_serial;
    uint32_t acked_serial;
    int acked_once;
    int mapped;
};

static void notify_lock_change(ts_server *s, int locked) {
    if (s->on_lock_change_cb) {
        s->on_lock_change_cb(s->lock_change_user, locked);
    }
    ts_server_flush_clients(s);
}

static void lock_res_dtor(struct wl_resource *r) {
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s || s->active_lock_res != r) return;

    s->active_lock_res = NULL;
    s->active_lock_client = NULL;
    if (s->session_lock_latched && s->session_lock_ever_sent) {
        /* Client died AFTER locked event was sent: NEVER unlock automatically. */
        s->session_lock_state = 2;
        fprintf(stderr, "[session-lock] lock resource gone after locked; session remains locked (solid fallback)\n");
        notify_lock_change(s, 1);
    } else {
        /* Died (or errored out) before locked event was presented: cancel pending lock. */
        s->session_lock_latched = 0;
        s->session_lock_state = 0;
        s->session_lock_ever_sent = 0;
        fprintf(stderr, "[session-lock] lock resource gone before locked event; pending lock cancelled\n");
        notify_lock_change(s, 0);
    }
}

static void lock_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s) {
        wl_resource_destroy(r);
        return;
    }
    /* Refused/secondary lock objects (not the active session lock) can be destroyed freely. */
    if (s->active_lock_res != r) {
        wl_resource_destroy(r);
        return;
    }
    /* Spec: invalid_destroy when attempting to destroy session lock after locked event was sent. */
    if (s->session_lock_ever_sent) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_INVALID_DESTROY,
                               "session lock already locked; use unlock_and_destroy");
        return;
    }
    /* Cancel pending lock before locked event was presented. */
    s->session_lock_latched = 0;
    s->session_lock_state = 0;
    s->session_lock_ever_sent = 0;
    s->active_lock_res = NULL;
    s->active_lock_client = NULL;
    wl_resource_destroy(r);
    notify_lock_change(s, 0);
}

static void lock_surf_res_dtor(struct wl_resource *r) {
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)wl_resource_get_user_data(r);
    if (!st) return;
    if (st->sc && st->sc->lock_ls_state == st) {
        st->sc->lock_ls_state = NULL;
    }
    wl_resource_set_user_data(r, NULL);
    free(st);
}

static void lock_surf_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void lock_surf_handle_ack(struct wl_client *client, struct wl_resource *r, uint32_t serial) {
    (void)client;
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)wl_resource_get_user_data(r);
    if (!st) return;
    if (serial == 0 || serial != st->cfg_serial) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_SURFACE_V1_ERROR_INVALID_SERIAL,
                               "ack_configure with unknown serial %u", serial);
        return;
    }
    st->acked_serial = serial;
    st->acked_once = 1;
}

static const struct ext_session_lock_surface_v1_interface lock_surf_impl = {
    .destroy = lock_surf_handle_destroy,
    .ack_configure = lock_surf_handle_ack,
};

static void lock_handle_get_surface(struct wl_client *client, struct wl_resource *r, uint32_t id,
                                    struct wl_resource *surface, struct wl_resource *output) {
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s || !surface || !output) return;

    if (s->active_lock_res != r || !s->session_lock_latched) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_INVALID_UNLOCK, "lock object is not active");
        return;
    }
    if (wl_resource_get_client(surface) != client || wl_resource_get_client(output) != client) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "surface/output belongs to another client");
        return;
    }
    ts_surface_ctx *sc = ts_server_find_surface_by_wl(s, surface);
    if (!sc || sc->role != 0 || sc->xds != NULL || sc->lock_ls_state != NULL) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_ROLE, "surface already has a role");
        return;
    }
    if (sc->has_buffer || sc->pending_buffer != NULL || sc->current_buffer != NULL) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_ALREADY_CONSTRUCTED,
                               "surface already has or had a buffer");
        return;
    }
    uint32_t out_id = wl_resource_get_id(output);
    ts_surface_ctx *it;
    wl_list_for_each(it, &s->surfaces, link) {
        if (it->role == TS_ROLE_LOCK && it->lock_ls_state != NULL && it->wl_res &&
            wl_resource_get_client(it->wl_res) == client) {
            struct ts_lock_surf_state *ost = (struct ts_lock_surf_state *)it->lock_ls_state;
            if (ost->output_id == out_id) {
                wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_DUPLICATE_OUTPUT,
                                       "lock surface already exists for this output");
                return;
            }
        }
    }

    struct wl_resource *lsr = wl_resource_create(client, &ext_session_lock_surface_v1_interface, 1, id);
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)calloc(1, sizeof(*st));
    if (!lsr || !st) {
        if (lsr) wl_resource_destroy(lsr);
        free(st);
        wl_client_post_no_memory(client);
        return;
    }
    st->lsr = lsr;
    st->sc = sc;
    st->surface_id = sc->id;
    st->output_id = out_id;
    wl_resource_set_implementation(lsr, &lock_surf_impl, st, lock_surf_res_dtor);

    sc->role = TS_ROLE_LOCK;
    sc->lock_ls_state = st;
    sc->sub_parent = NULL;

    uint32_t serial = wl_display_next_serial(s->display);
    st->cfg_serial = serial;
    ext_session_lock_surface_v1_send_configure(lsr, serial, (uint32_t)s->out_w, (uint32_t)s->out_h);
    ts_server_flush_clients(s);
}

static void lock_handle_unlock_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s) return;
    if (s->active_lock_res != r || !s->session_lock_ever_sent || s->session_lock_state != 2) {
        wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_INVALID_UNLOCK,
                               "unlock requested but locked event was never sent");
        return;
    }

    /* Explicit unlock: clear state BEFORE wl_resource_destroy triggers lock_res_dtor. */
    s->session_lock_latched = 0;
    s->session_lock_state = 0;
    s->session_lock_ever_sent = 0;
    s->active_lock_res = NULL;
    s->active_lock_client = NULL;
    s->session_lock_completed_total++;

    fprintf(stderr, "[session-lock] unlocked via unlock_and_destroy (completed_total=%d)\n", s->session_lock_completed_total);
    wl_resource_destroy(r);
    notify_lock_change(s, 0);
}

static const struct ext_session_lock_v1_interface lock_impl = {
    .destroy = lock_handle_destroy,
    .get_lock_surface = lock_handle_get_surface,
    .unlock_and_destroy = lock_handle_unlock_destroy,
};

static void lock_mgr_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void lock_mgr_handle_lock(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s) return;

    struct wl_resource *lock_res = wl_resource_create(client, &ext_session_lock_v1_interface, 1, id);
    if (!lock_res) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(lock_res, &lock_impl, s, lock_res_dtor);

    if (s->session_lock_latched && s->active_lock_res != NULL) {
        /* Another lock owner already manages the session: refuse without disturbing it. */
        fprintf(stderr, "[session-lock] lock request while already owned; sending finished\n");
        ext_session_lock_v1_send_finished(lock_res);
        ts_server_flush_clients(s);
        return;
    }

    /* Either fresh lock or takeover after previous lock client died while locked. */
    int was_latched = s->session_lock_latched;
    s->session_lock_latched = 1;
    s->session_lock_state = 1; /* locking: hide normal surfaces immediately; send locked after present */
    s->session_lock_ever_sent = 0;
    s->active_lock_res = lock_res;
    s->active_lock_client = client;

    /* Cancel any active drag-and-drop so icon/offers never leak across lock boundary. */
    ts_dnd_cancel_for_lock(s);

    /* Remove keyboard and pointer focus from normal applications immediately. */
    ts_keyboard_set_focus(s, 0);
    fprintf(stderr, "[session-lock] locking requested by client pid/client=%p takeover=%d\n",
            (void *)client, was_latched);

    notify_lock_change(s, 1);
}

static const struct ext_session_lock_manager_v1_interface lock_mgr_impl = {
    .destroy = lock_mgr_handle_destroy,
    .lock = lock_mgr_handle_lock,
};

static void lock_mgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version > 1 ? 1 : version;
    struct wl_resource *r = wl_resource_create(client, &ext_session_lock_manager_v1_interface, v, id);
    if (r) wl_resource_set_implementation(r, &lock_mgr_impl, data, NULL);
}

int ts_session_lock_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_session_lock = wl_global_create(s->display, &ext_session_lock_manager_v1_interface,
                                         1, s, lock_mgr_bind);
    return s->g_session_lock ? 0 : -1;
}

void ts_session_lock_cleanup(ts_server *s) {
    (void)s;
}

void ts_session_lock_set_change_cb(ts_server *s,
                                   void (*cb)(void *user, int locked), void *user) {
    if (!s) return;
    s->on_lock_change_cb = cb;
    s->lock_change_user = user;
}

int ts_session_lock_is_locked(ts_server *s) {
    return (s && s->session_lock_latched) ? 1 : 0;
}

int ts_session_lock_completed_count(ts_server *s) {
    return s ? s->session_lock_completed_total : 0;
}

void ts_session_lock_after_present(ts_server *s) {
    if (!s || !s->session_lock_latched || s->session_lock_state != 1) return;

    if (s->active_lock_res != NULL) {
        ext_session_lock_v1_send_locked(s->active_lock_res);
        s->session_lock_ever_sent = 1;
        fprintf(stderr, "[session-lock] locked frame presented; locked event sent\n");
    }
    s->session_lock_state = 2;
    ts_server_flush_clients(s);
}

int ts_session_lock_on_surface_commit(ts_surface_ctx *sc) {
    if (!sc || sc->role != TS_ROLE_LOCK) return 0;
    ts_server *s = sc->server;
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)sc->lock_ls_state;
    if (!st || !st->lsr) return 1;

    if (!st->acked_once) {
        wl_resource_post_error(st->lsr, EXT_SESSION_LOCK_SURFACE_V1_ERROR_COMMIT_BEFORE_FIRST_ACK,
                               "surface committed before first ack_configure");
        return 1;
    }
    if (!sc->has_buffer || sc->pending_buffer == NULL) {
        wl_resource_post_error(st->lsr, EXT_SESSION_LOCK_SURFACE_V1_ERROR_NULL_BUFFER,
                               "surface committed with a null buffer");
        return 1;
    }
    if (sc->pending_w != s->out_w || sc->pending_h != s->out_h) {
        wl_resource_post_error(st->lsr, EXT_SESSION_LOCK_SURFACE_V1_ERROR_DIMENSIONS_MISMATCH,
                               "lock surface size %dx%d != output %dx%d",
                               sc->pending_w, sc->pending_h, s->out_w, s->out_h);
        return 1;
    }
    return 0;
}

void ts_session_lock_after_commit(ts_surface_ctx *sc) {
    if (!sc || sc->role != TS_ROLE_LOCK || !sc->server) return;
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)sc->lock_ls_state;
    if (st) st->mapped = 1;
    if (sc->server->session_lock_latched && sc->server->kb_focus_id != sc->id) {
        ts_keyboard_set_focus(sc->server, sc->id);
    }
}

void ts_session_lock_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc) return;
    struct ts_lock_surf_state *st = (struct ts_lock_surf_state *)sc->lock_ls_state;
    if (!st) return;
    st->sc = NULL;
    sc->lock_ls_state = NULL;
    if (st->lsr) {
        struct wl_resource *r = st->lsr;
        wl_resource_destroy(r); /* calls lock_surf_res_dtor -> frees st */
    } else {
        free(st);
    }
}
