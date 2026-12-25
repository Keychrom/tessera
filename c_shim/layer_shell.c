#include "shim_internal.h"
#include "wlr-layer-shell-server-protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------
 * wlr-layer-shell-unstable-v1 server shim.
 * Role = 4. Initial buffer commit sends configure (or delegates size to
 * Odin via on_layer_need_configure) and holds the buffer until ack; after
 * ack, normal surface commit path promotes the buffer.
 * ------------------------------------------------------------------ */

int ts_server_is_layer_surface(ts_server *s, uint64_t surface_id) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    return sc && sc->role == 4;
}

static void notify_layer_state(ts_surface_ctx *sc) {
    if (!sc->layer_st) return;
    struct layer_state *ls = sc->layer_st;
    ls->dirty = 0;
    if (sc->server->layer_hooks.on_layer_state) {
        sc->server->layer_hooks.on_layer_state(sc->server->layer_user, sc->id,
            ls->width, ls->height, ls->anchor, ls->exclusive_zone, ls->exclusive_edge,
            ls->margin_left, ls->margin_right, ls->margin_top, ls->margin_bottom,
            ls->keyboard_interactivity, ls->layer);
    }
    /* If mapped, trigger a fresh configure cycle for new size / geometry. */
    if (sc->layer_cfg_sent) {
        ls->dirty = 1;
        if (sc->server->layer_hooks.on_layer_need_configure) {
            sc->server->layer_hooks.on_layer_need_configure(sc->server->layer_user, sc->id);
        }
    }
}

static void ls_set_size(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    if (sc->layer_st->width != w || sc->layer_st->height != h) {
        sc->layer_st->width = w;
        sc->layer_st->height = h;
        notify_layer_state(sc);
    }
}

static void ls_set_anchor(struct wl_client *c, struct wl_resource *r, uint32_t anchor) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->anchor = anchor;
    notify_layer_state(sc);
}

static void ls_set_exclusive_zone(struct wl_client *c, struct wl_resource *r, int32_t zone) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->exclusive_zone = zone;
    notify_layer_state(sc);
}

static void ls_set_margin(struct wl_client *c, struct wl_resource *r, int32_t top, int32_t right, int32_t bottom, int32_t left) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->margin_top = top;
    sc->layer_st->margin_right = right;
    sc->layer_st->margin_bottom = bottom;
    sc->layer_st->margin_left = left;
    notify_layer_state(sc);
}

static void ls_set_keyboard_interactivity(struct wl_client *c, struct wl_resource *r, uint32_t kbd) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->keyboard_interactivity = kbd;
    notify_layer_state(sc);
}

static void ls_get_popup(struct wl_client *c, struct wl_resource *r, struct wl_resource *popup) {
    (void)c; (void)r;
    if (popup) wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SURFACE_STATE,
                                     "layer popups are not supported yet");
}

static void ls_ack_configure(struct wl_client *c, struct wl_resource *r, uint32_t serial) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    if (serial == sc->layer_cfg_serial) {
        sc->layer_acked_serial = serial;
        sc->layer_st->configured = 1;
    } else if (sc->layer_acked_serial == 0) {
        /* Permissive fallback for clients acking an older configure serial once. */
        sc->layer_acked_serial = serial;
    }
}

static void ls_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void ls_set_layer(struct wl_client *c, struct wl_resource *r, uint32_t layer) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    if (layer > ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) return;
    sc->layer_st->layer = layer;
    notify_layer_state(sc);
}

static void ls_set_exclusive_edge(struct wl_client *c, struct wl_resource *r, uint32_t edge) {
    (void)c;
    ts_surface_ctx *sc = wl_resource_get_user_data(r);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->exclusive_edge = edge;
    notify_layer_state(sc);
}

static const struct zwlr_layer_surface_v1_interface layer_surface_impl = {
    .set_size = ls_set_size,
    .set_anchor = ls_set_anchor,
    .set_exclusive_zone = ls_set_exclusive_zone,
    .set_margin = ls_set_margin,
    .set_keyboard_interactivity = ls_set_keyboard_interactivity,
    .get_popup = ls_get_popup,
    .ack_configure = ls_ack_configure,
    .destroy = ls_destroy,
    .set_layer = ls_set_layer,
    .set_exclusive_edge = ls_set_exclusive_edge,
};

/* gls_get_layer_surface creates a zwlr_layer_surface_v1 with its own destroy tracking. */
struct layer_res_wrap {
    ts_surface_ctx *sc;
    struct wl_listener destroy_listener;
};

static void layer_res_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct layer_res_wrap *w = wl_container_of(l, w, destroy_listener);
    ts_surface_ctx *sc = w->sc;
    if (sc) {
        uint64_t sid = sc->id;
        sc->layer_res = NULL;
        if (sc->layer_st) {
            free(sc->layer_st->namespace_str);
            free(sc->layer_st);
            sc->layer_st = NULL;
        }
        sc->role = 0;
        if (sc->server->layer_hooks.on_layer_destroyed) {
            sc->server->layer_hooks.on_layer_destroyed(sc->server->layer_user, sid);
        }
    }
    free(w);
}

static void gls_get_layer_surface(struct wl_client *client, struct wl_resource *r,
                                  uint32_t id, struct wl_resource *surface,
                                  struct wl_resource *output, uint32_t layer, const char *namespace_str) {
    (void)output;
    ts_server *s = wl_resource_get_user_data(r);
    ts_surface_ctx *sc = surface ? ts_server_find_surface_by_wl(s, surface) : NULL;
    if (!sc) {
        wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SURFACE_STATE, "unknown surface");
        return;
    }
    if (layer > ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) {
        wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_INVALID_LAYER, "invalid layer %u", layer);
        return;
    }
    if (sc->role != 0 || sc->xds || sc->sub_res) {
        wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_ROLE, "surface already has a role");
        return;
    }

    uint32_t ver = wl_resource_get_version(r);
    struct wl_resource *lsr = wl_resource_create(client, &zwlr_layer_surface_v1_interface, ver, id);
    if (!lsr) return;

    struct layer_res_wrap *w = calloc(1, sizeof(*w));
    struct layer_state *ls = calloc(1, sizeof(*ls));
    if (!w || !ls) {
        free(w); free(ls);
        wl_resource_destroy(lsr);
        return;
    }
    ls->layer = layer;
    ls->namespace_str = namespace_str ? strdup(namespace_str) : NULL;

    sc->role = 4;
    sc->layer_res = lsr;
    sc->layer_st = ls;
    sc->layer_cfg_sent = 0;
    sc->layer_cfg_serial = 0;
    sc->layer_acked_serial = 0;

    wl_resource_set_implementation(lsr, &layer_surface_impl, sc, NULL);
    w->sc = sc;
    w->destroy_listener.notify = layer_res_on_destroy;
    wl_resource_add_destroy_listener(lsr, &w->destroy_listener);



    if (s->layer_hooks.on_layer_created) {
        s->layer_hooks.on_layer_created(s->layer_user, sc->id, layer, namespace_str ? namespace_str : "");
    }
    notify_layer_state(sc);
}

static void gls_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const struct zwlr_layer_shell_v1_interface layer_shell_impl = {
    .get_layer_surface = gls_get_layer_surface,
    .destroy = gls_destroy,
};

static void gls_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *s = data;
    uint32_t v = version > 5 ? 5 : version;
    struct wl_resource *r = wl_resource_create(client, &zwlr_layer_shell_v1_interface, v, id);
    if (r) wl_resource_set_implementation(r, &layer_shell_impl, s, NULL);
}

int ts_layer_shell_init(ts_server *s) {
    s->g_layer_shell = wl_global_create(s->display, &zwlr_layer_shell_v1_interface, 5, s, gls_bind);
    return s->g_layer_shell ? 0 : -1;
}

void ts_layer_shell_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc) return;
    if (sc->layer_res) {
        struct wl_resource *r = sc->layer_res;
        sc->layer_res = NULL;
        /* Destroy the layer resource; its destroy listener frees layer_st. */
        wl_resource_destroy(r);
    } else if (sc->layer_st) {
        free(sc->layer_st->namespace_str);
        free(sc->layer_st);
        sc->layer_st = NULL;
    }
}

int ts_layer_send_configure(ts_server *s, uint64_t surface_id, uint32_t w, uint32_t h) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || sc->role != 4 || !sc->layer_res || !sc->layer_st) return -1;
    /* Per wlr-layer-shell, 0 width/height in configure lets the client choose that dimension. */
    sc->layer_cfg_serial = wl_display_next_serial(s->display);
    sc->layer_st->last_cfg_serial = sc->layer_cfg_serial;
    sc->layer_st->dirty = 0;
    sc->layer_cfg_sent = 1;
    zwlr_layer_surface_v1_send_configure(sc->layer_res, sc->layer_cfg_serial, w, h);
    ts_server_flush_clients(s);
    return 0;
}

void ts_layer_set_layer(ts_server *s, uint64_t surface_id, uint32_t layer) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || !sc->layer_st) return;
    sc->layer_st->layer = layer;
    if (sc->server->layer_hooks.on_layer_state) {
        struct layer_state *ls = sc->layer_st;
        sc->server->layer_hooks.on_layer_state(sc->server->layer_user, sc->id,
            ls->width, ls->height, ls->anchor, ls->exclusive_zone, ls->exclusive_edge,
            ls->margin_left, ls->margin_right, ls->margin_top, ls->margin_bottom,
            ls->keyboard_interactivity, ls->layer);
    }
}

void ts_server_set_layer_hooks(ts_server *s, const ts_layer_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->layer_hooks = *hooks;
    s->layer_user = user;
}

/* Returns non-zero if commit was consumed by layer initial-ack gating. */
int ts_layer_on_surface_commit(ts_surface_ctx *sc) {
    if (!sc || sc->role != 4 || !sc->layer_st) return 0;
    struct layer_state *ls = sc->layer_st;
    if (!sc->layer_cfg_sent || ls->dirty) {
        uint32_t sent_before = sc->layer_st->last_cfg_serial;
        if (sc->server->layer_hooks.on_layer_need_configure) {
            sc->server->layer_hooks.on_layer_need_configure(sc->server->layer_user, sc->id);
        }
        if (sc->layer_st->last_cfg_serial == sent_before || sc->layer_st->dirty) {
            uint32_t cw = ls->width;
            uint32_t ch = ls->height;
            uint32_t lr_mask = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
            uint32_t tb_mask = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
            if (ls->width == 0 && (ls->anchor & lr_mask) == lr_mask) cw = (uint32_t)(sc->server->out_w > 0 ? sc->server->out_w : 1280);
            if (ls->height == 0 && (ls->anchor & tb_mask) == tb_mask) ch = (uint32_t)(sc->server->out_h > 0 ? sc->server->out_h : 720);
            ts_layer_send_configure(sc->server, sc->id, cw, ch);
        }
        /* Hold any pre-configure buffer and release it cleanly. */
            if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
            sc->pending_buffer = NULL;
            sc->has_buffer = 0;
            ts_flush_frame_callbacks(sc);
            return 1;
        }
        if (!ls->configured) {
        /* Waiting for initial ack_configure: release pre-ack buffer, do not map yet. */
        if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
        sc->pending_buffer = NULL;
        sc->has_buffer = 0;
        ts_flush_frame_callbacks(sc);
        return 1;
    }
    return 0;
}
