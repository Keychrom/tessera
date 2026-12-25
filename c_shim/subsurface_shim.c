/* wl_subcompositor / wl_subsurface implementation (M3b). */
#define _GNU_SOURCE
#include "shim_internal.h"
#include <stdio.h>
#include <string.h>

void ts_surface_promote_pending_public(ts_surface_ctx *sc) {
    if (!sc) return;
    if (sc->pending_buffer && sc->pending_buffer != sc->current_buffer) {
        if (sc->current_buffer) wl_buffer_send_release(sc->current_buffer);
        sc->current_buffer = sc->pending_buffer;
    }
    if (sc->pending_buffer == sc->current_buffer) sc->current_buffer = NULL;
    sc->pending_buffer = NULL;
    sc->current_w = sc->has_buffer ? sc->pending_w : 0;
    sc->current_h = sc->has_buffer ? sc->pending_h : 0;
    sc->current_scale = sc->pending_scale;
    int has_buf = sc->has_buffer;
    sc->has_buffer = 0;
    if (sc->server->hooks.on_surface_committed) {
        sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->current_w, sc->current_h, has_buf);
    }
}

void ts_surface_promote_pending_for_sub(ts_surface_ctx *sc, int release_only) {
    if (!sc) return;
    if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
    sc->pending_buffer = NULL;
    sc->has_buffer = 0;
    if (release_only && sc->staged_buffer) {
        wl_buffer_send_release(sc->staged_buffer);
        sc->staged_buffer = NULL;
    }
}

struct wl_list *ts_server_sub_order_list(ts_server *s) {
    return s ? &s->sub_order : NULL;
}

void ts_subsurface_remove_from_order(ts_surface_ctx *sc) {
    if (!sc) return;
    if (sc->sub_in_order) {
        wl_list_remove(&sc->sub_order_link);
        sc->sub_in_order = 0;
        wl_list_init(&sc->sub_order_link);
    }
}

static int is_descendant_of(ts_surface_ctx *sc, ts_surface_ctx *ancestor) {
    for (ts_surface_ctx *p = sc ? sc->sub_parent : NULL; p; p = p->sub_parent) {
        if (p == ancestor) return 1;
    }
    return 0;
}

static void subsurface_destroy_cb(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    ts_surface_ctx *sc = (ts_surface_ctx *)wl_resource_get_user_data(r);
    if (sc && sc->sub_res == r) {
        ts_subsurface_remove_from_order(sc);
        if (sc->sub_parent && sc->server->sub_hooks.on_subsurface_destroyed) {
            sc->server->sub_hooks.on_subsurface_destroyed(sc->server->sub_user, sc->id);
        }
        if (sc->staged_buffer) {
            wl_buffer_send_release(sc->staged_buffer);
            sc->staged_buffer = NULL;
        }
        sc->sub_res = NULL;
        sc->sub_parent = NULL;
        sc->sub_staged = 0;
        sc->role = 0;
    }
    wl_resource_destroy(r);
}

static void subsurface_set_position(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc) return;
    sc->pending_sub_x = x;
    sc->pending_sub_y = y;
    if (!sc->sub_sync) {
        sc->sub_x = x;
        sc->sub_y = y;
        if (sc->sub_parent && sc->server->sub_hooks.on_subsurface_position) {
            sc->server->sub_hooks.on_subsurface_position(sc->server->sub_user, sc->id, x, y);
        }
    }
}

/* Insert self (sub_res r) immediately above/below sibling list element */
static void subsurface_reorder(ts_surface_ctx *sc, struct wl_resource *sib_res, int above) {
    if (!sc || !sib_res || !sc->sub_in_order) return;
    ts_surface_ctx *sib = (ts_surface_ctx *)wl_resource_get_user_data(sib_res);
    if (!sib || sib == sc || sib->sub_parent != sc->sub_parent) return;
    if (!sib->sub_in_order) return;
    wl_list_remove(&sc->sub_order_link);
    if (above) wl_list_insert(&sib->sub_order_link, &sc->sub_order_link);
    else wl_list_insert(sib->sub_order_link.prev, &sc->sub_order_link);
}

static void subsurface_place_above(struct wl_client *c, struct wl_resource *r, struct wl_resource *sib) {
    (void)c;
    subsurface_reorder((ts_surface_ctx *)wl_resource_get_user_data(r), sib, 1);
}

static void subsurface_place_below(struct wl_client *c, struct wl_resource *r, struct wl_resource *sib) {
    (void)c;
    subsurface_reorder((ts_surface_ctx *)wl_resource_get_user_data(r), sib, 0);
}

static void subsurface_set_sync(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (sc) sc->sub_sync = 1;
}

static void subsurface_set_desync(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc) return;
    sc->sub_sync = 0;
    if (sc->sub_staged) {
        /* Desync takes effect immediately for already-committed staged state */
        sc->sub_staged = 0;
        if (sc->staged_buffer || sc->staged_has_buffer == 0) {
            int has_buf;
            if (sc->staged_buffer) {
                if (sc->current_buffer && sc->current_buffer != sc->staged_buffer) {
                    wl_buffer_send_release(sc->current_buffer);
                }
                sc->current_buffer = sc->staged_buffer;
                sc->current_w = sc->staged_w;
                sc->current_h = sc->staged_h;
                sc->current_scale = sc->staged_scale;
            }
            sc->staged_buffer = NULL;
            has_buf = sc->current_buffer != NULL;
            sc->sub_x = sc->pending_sub_x;
            sc->sub_y = sc->pending_sub_y;
            if (sc->sub_parent && sc->server->sub_hooks.on_subsurface_position) {
                sc->server->sub_hooks.on_subsurface_position(sc->server->sub_user, sc->id, sc->sub_x, sc->sub_y);
            }
            if (sc->server->hooks.on_surface_committed) {
                sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->current_w, sc->current_h, has_buf);
            }
            ts_flush_frame_callbacks(sc);
        }
    }
}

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
    int was_active = (sc->sub_parent != NULL);
    ts_subsurface_remove_from_order(sc);
    if (sc->staged_buffer) {
        wl_buffer_send_release(sc->staged_buffer);
        sc->staged_buffer = NULL;
    }
    sc->sub_res = NULL;
    sc->sub_parent = NULL;
    sc->sub_staged = 0;
    if (sc->role == 3) sc->role = 0;
    if (was_active && sc->server && sc->server->sub_hooks.on_subsurface_destroyed) {
        sc->server->sub_hooks.on_subsurface_destroyed(sc->server->sub_user, sc->id);
    }
}

static void subcomp_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void subcomp_get_subsurface(struct wl_client *client, struct wl_resource *scr, uint32_t id,
                                   struct wl_resource *surf, struct wl_resource *parent) {
    ts_surface_ctx *sc = wl_resource_get_user_data(surf);
    ts_surface_ctx *psc = wl_resource_get_user_data(parent);
    ts_server *srv = sc ? sc->server : NULL;
    if (!srv) return;
    if (!sc || !psc || sc == psc || sc->role != 0 || sc->xds || sc->sub_res) {
        wl_resource_post_error(scr, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "invalid subsurface");
        return;
    }
    /* Reject ancestor cycles */
    for (ts_surface_ctx *p = psc; p; p = p->sub_parent) {
        if (p == sc) {
            wl_resource_post_error(scr, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "subsurface cycle");
            return;
        }
    }
    struct wl_resource *r = wl_resource_create(client, &wl_subsurface_interface, 1, id);
    if (!r) return;
    sc->role = 3;
    sc->sub_parent = psc;
    sc->sub_res = r;
    sc->sub_sync = 1; /* subsurfaces default to synchronized with parent */
    sc->pending_sub_x = sc->sub_x = 0;
    sc->pending_sub_y = sc->sub_y = 0;
    wl_list_init(&sc->sub_order_link);
    wl_list_insert(srv->sub_order.prev, &sc->sub_order_link); /* push to top (end) */
    sc->sub_in_order = 1;
    sc->sub_destroy_listener.notify = subsurface_on_destroy_resource;
    wl_resource_set_implementation(r, &subsurface_impl, sc, NULL);
    wl_resource_add_destroy_listener(r, &sc->sub_destroy_listener);
    if (srv->sub_hooks.on_subsurface_created) {
        srv->sub_hooks.on_subsurface_created(srv->sub_user, sc->id, psc->id, sc->sub_x, sc->sub_y);
    }
}

static const struct wl_subcompositor_interface subcomp_impl = {
    .destroy = subcomp_destroy,
    .get_subsurface = subcomp_get_subsurface,
};

void ts_subcomp_bind_public(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    uint32_t v = version < 1 ? version : 1;
    struct wl_resource *r = wl_resource_create(client, &wl_subcompositor_interface, v, id);
    if (r) wl_resource_set_implementation(r, &subcomp_impl, data, NULL);
}

int ts_subsurface_init(ts_server *s) {
    if (!s) return -1;
    wl_list_init(&s->sub_order);
    return 0;
}

/* Returns 1 when handled here (sync staged, or promoted+reported). */
int ts_subsurface_on_surface_commit(ts_surface_ctx *sc) {
    if (!sc || sc->role != 3) return 0;
    ts_server *srv = sc->server;
    if (!sc->sub_parent) {
        /* Parent gone: drop buffer without compositing */
        if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
        sc->pending_buffer = NULL;
        sc->has_buffer = 0;
        ts_flush_frame_callbacks(sc);
        return 1;
    }

    if (sc->sub_sync) {
        /* Sync mode: stage into child slot and promote when the root ancestor commits. */
        if (sc->staged_buffer) wl_buffer_send_release(sc->staged_buffer);
        sc->staged_buffer = sc->pending_buffer;
        sc->pending_buffer = NULL;
        sc->staged_w = sc->has_buffer ? sc->pending_w : sc->current_w;
        sc->staged_h = sc->has_buffer ? sc->pending_h : sc->current_h;
        sc->staged_scale = sc->pending_scale;
        sc->staged_has_buffer = sc->has_buffer;
        sc->staged_sub_x = sc->pending_sub_x;
        sc->staged_sub_y = sc->pending_sub_y;
        sc->has_buffer = 0;
        sc->sub_staged = 1;
        /* If parent is a desynced subsurface, promote staged descendants immediately. */
        ts_surface_ctx *p = sc->sub_parent;
        if (p && p->role == 3 && !p->sub_sync) {
            ts_subsurface_on_parent_commit(p);
        }
        return 1;
    }

    /* Desync -> promote immediately */
    if (sc->pending_buffer) {
        if (sc->current_buffer && sc->current_buffer != sc->pending_buffer) {
            wl_buffer_send_release(sc->current_buffer);
        }
        sc->current_buffer = sc->pending_buffer;
        sc->current_w = sc->pending_w;
        sc->current_h = sc->pending_h;
        sc->current_scale = sc->pending_scale;
    }
    sc->pending_buffer = NULL;
    sc->has_buffer = 0;
    int has_buf = sc->current_buffer != NULL;
    sc->sub_x = sc->pending_sub_x;
    sc->sub_y = sc->pending_sub_y;
    if (srv->sub_hooks.on_subsurface_position) {
        srv->sub_hooks.on_subsurface_position(srv->sub_user, sc->id, sc->sub_x, sc->sub_y);
    }
    if (srv->hooks.on_surface_committed) {
        srv->hooks.on_surface_committed(srv->user, sc->id, sc->current_w, sc->current_h, has_buf);
    }
    ts_flush_frame_callbacks(sc);
    ts_server_flush_clients(srv);
    return 1;
}

int ts_surface_is_sync_subsurface(ts_server *s, uint64_t surface_id) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    return (sc && sc->role == 3 && sc->sub_sync) ? 1 : 0;
}

int ts_subsurface_collect_order(ts_server *s, uint64_t *out_ids, int max_count) {
    if (!s || !out_ids || max_count <= 0) return 0;
    int n = 0;
    ts_surface_ctx *sc;
    wl_list_for_each(sc, &s->sub_order, sub_order_link) {
        if (sc->sub_in_order && sc->sub_parent && n < max_count) out_ids[n++] = sc->id;
    }
    return n;
}

/* Promote staged sync children of psc (and their nested staged descendants). */
int ts_subsurface_on_parent_commit(ts_surface_ctx *psc) {
    if (!psc) return 0;
    int promoted = 0;
    /* Walk snapshot array in bottom->top order; promote all staged descendants
       that are still waiting on psc (or an already-promoted child). */
    uint64_t ids[256];
    int n = ts_subsurface_collect_order(psc->server, ids, 256);
    for (int i = 0; i < n; i++) {
        ts_surface_ctx *sc = ts_server_find_surface(psc->server, ids[i]);
        if (!sc || !is_descendant_of(sc, psc) || !sc->sub_staged) continue;
        /* Only promote direct children here; children of subsurfaces promote via recursion */
        if (sc->sub_parent != psc) continue;
        sc->sub_staged = 0;
        if (sc->staged_buffer) {
            if (sc->current_buffer && sc->current_buffer != sc->staged_buffer) {
                wl_buffer_send_release(sc->current_buffer);
            }
            sc->current_buffer = sc->staged_buffer;
            sc->current_w = sc->staged_w;
            sc->current_h = sc->staged_h;
            sc->current_scale = sc->staged_scale;
        }
        sc->staged_buffer = NULL;
        sc->sub_x = sc->staged_sub_x;
        sc->sub_y = sc->staged_sub_y;
        int has_buf = sc->current_buffer != NULL;
        if (psc->server->sub_hooks.on_subsurface_position) {
            psc->server->sub_hooks.on_subsurface_position(psc->server->sub_user, sc->id, sc->sub_x, sc->sub_y);
        }
        if (psc->server->hooks.on_surface_committed) {
            psc->server->hooks.on_surface_committed(psc->server->user, sc->id, sc->current_w, sc->current_h, has_buf);
        }
        ts_flush_frame_callbacks(sc);
        promoted = 1;
        /* Also promote nested sync subsurfaces whose parent just promoted */
        (void)ts_subsurface_on_parent_commit(sc);
    }
    return promoted;
}

void ts_subsurface_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->server) return;
    ts_subsurface_remove_from_order(sc);
    if (sc->staged_buffer) {
        wl_buffer_send_release(sc->staged_buffer);
        sc->staged_buffer = NULL;
    }
    if (sc->sub_res) {
        struct wl_resource *r = sc->sub_res;
        sc->sub_res = NULL;
        wl_resource_destroy(r);
    }
    /* Detach direct subsurface children so they stop rendering */
    uint64_t ids[256];
    int n = ts_subsurface_collect_order(sc->server, ids, 256);
    for (int i = 0; i < n; i++) {
        ts_surface_ctx *child = ts_server_find_surface(sc->server, ids[i]);
        if (child && child->sub_parent == sc) child->sub_parent = NULL;
    }
    sc->sub_parent = NULL;
    sc->sub_staged = 0;
    if (sc->role == 3) sc->role = 0;
}

ts_surface_ctx *ts_subsurface_root_ancestor(ts_surface_ctx *sc) {
    if (!sc) return NULL;
    int guard = 0;
    while (sc && sc->sub_parent && guard++ < 64) sc = sc->sub_parent;
    return sc;
}
