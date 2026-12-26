#include "shim_internal.h"
#define s_out_w(x) ((x) && (x)->sc && (x)->sc->server && (x)->sc->server->out_w > 0 ? (x)->sc->server->out_w : 1280)
#define s_out_h(x) ((x) && (x)->sc && (x)->sc->server && (x)->sc->server->out_h > 0 ? (x)->sc->server->out_h : 720)
#include "xdg_shim.h"
#include "xdg-shell-server-protocol.h"
#include "xdg-decoration-server-protocol.h"

#include <stdlib.h>
#include <string.h>

#define XDG_DECO_MODE_CLIENT_SIDE 1
#define XDG_DECO_MODE_SERVER_SIDE 2

static struct wl_list g_wm_base_clients;
static bool g_wm_base_clients_init = false;

/* ---------- Pure positioner helper ---------- */

int ts_positioner_compute(const int32_t *size_wh, const int32_t *anchor_xywh,
                          uint32_t anchor, uint32_t gravity, uint32_t adj,
                          int32_t offset_x, int32_t offset_y,
                          int32_t parent_w, int32_t parent_h,
                          int32_t *out_x, int32_t *out_y,
                          int32_t *out_w, int32_t *out_h) {
    int32_t w = size_wh[0], h = size_wh[1];
    if (w <= 0 || h <= 0) return -1;
    int32_t ax = anchor_xywh[0], ay = anchor_xywh[1];
    int32_t aw = anchor_xywh[2], ah = anchor_xywh[3];

    int32_t x = ax + aw / 2, y = ay + ah / 2;
    switch (anchor) {
        case XDG_POSITIONER_ANCHOR_NONE: break;
        case XDG_POSITIONER_ANCHOR_TOP: y = ay; break;
        case XDG_POSITIONER_ANCHOR_BOTTOM: y = ay + ah; break;
        case XDG_POSITIONER_ANCHOR_LEFT: x = ax; break;
        case XDG_POSITIONER_ANCHOR_RIGHT: x = ax + aw; break;
        case XDG_POSITIONER_ANCHOR_TOP_LEFT: x = ax; y = ay; break;
        case XDG_POSITIONER_ANCHOR_BOTTOM_LEFT: x = ax; y = ay + ah; break;
        case XDG_POSITIONER_ANCHOR_TOP_RIGHT: x = ax + aw; y = ay; break;
        case XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT: x = ax + aw; y = ay + ah; break;
    }

    switch (gravity) {
        case XDG_POSITIONER_GRAVITY_NONE: x -= w / 2; y -= h / 2; break;
        case XDG_POSITIONER_GRAVITY_TOP: x -= w / 2; y -= h; break;
        case XDG_POSITIONER_GRAVITY_BOTTOM: x -= w / 2; break;
        case XDG_POSITIONER_GRAVITY_LEFT: x -= w; y -= h / 2; break;
        case XDG_POSITIONER_GRAVITY_RIGHT: y -= h / 2; break;
        case XDG_POSITIONER_GRAVITY_TOP_LEFT: x -= w; y -= h; break;
        case XDG_POSITIONER_GRAVITY_BOTTOM_LEFT: x -= w; break;
        case XDG_POSITIONER_GRAVITY_TOP_RIGHT: y -= h; break;
        case XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT: break;
    }
    x += offset_x;
    y += offset_y;

    int32_t pw = parent_w > 0 ? parent_w : 1280;
    int32_t ph = parent_h > 0 ? parent_h : 720;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X) && x < 0) x = 0;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y) && y < 0) y = 0;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X) && x + w > pw) x = pw - w;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y) && y + h > ph) y = ph - h;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_RESIZE_X) && x + w > pw) w = pw - x;
    if ((adj & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_RESIZE_Y) && y + h > ph) h = ph - y;
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    *out_x = x; *out_y = y; *out_w = w; *out_h = h;
    return 0;
}

/* ---------- Positioner ---------- */

struct positioner_ctx {
    int32_t size_wh[2];
    int32_t anchor_xywh[4];
    uint32_t anchor, gravity, adj;
    int32_t offset_x, offset_y;
    int32_t parent_w, parent_h;
};

static void pos_destroy_func(struct wl_resource *r) {
    free(wl_resource_get_user_data(r));
}

static void pos_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pos_set_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    struct positioner_ctx *pc = wl_resource_get_user_data(r);
    if (!pc) return;
    if (w <= 0 || h <= 0) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "size must be positive"); return; }
    pc->size_wh[0] = w; pc->size_wh[1] = h;
}
static void pos_set_anchor_rect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    struct positioner_ctx *pc = wl_resource_get_user_data(r);
    if (!pc) return;
    if (w < 0 || h < 0) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "anchor rect must be non-negative"); return; }
    pc->anchor_xywh[0] = x; pc->anchor_xywh[1] = y; pc->anchor_xywh[2] = w; pc->anchor_xywh[3] = h;
}
static void pos_set_anchor(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; struct positioner_ctx *pc = wl_resource_get_user_data(r); if (pc) pc->anchor = a; }
static void pos_set_gravity(struct wl_client *c, struct wl_resource *r, uint32_t g) { (void)c; struct positioner_ctx *pc = wl_resource_get_user_data(r); if (pc) pc->gravity = g; }
static void pos_set_adj(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; struct positioner_ctx *pc = wl_resource_get_user_data(r); if (pc) pc->adj = a; }
static void pos_set_offset(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; struct positioner_ctx *pc = wl_resource_get_user_data(r); if (pc) { pc->offset_x = x; pc->offset_y = y; } }
static void pos_set_reactive(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void pos_set_parent_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    struct positioner_ctx *pc = wl_resource_get_user_data(r);
    if (!pc || w <= 0 || h <= 0) return;
    pc->parent_w = w; pc->parent_h = h;
}
static void pos_set_parent_configure(struct wl_client *c, struct wl_resource *r, uint32_t serial) { (void)c; (void)r; (void)serial; }

static const struct xdg_positioner_interface positioner_impl = {
    .destroy = pos_destroy_req,
    .set_size = pos_set_size,
    .set_anchor_rect = pos_set_anchor_rect,
    .set_anchor = pos_set_anchor,
    .set_gravity = pos_set_gravity,
    .set_constraint_adjustment = pos_set_adj,
    .set_offset = pos_set_offset,
    .set_reactive = pos_set_reactive,
    .set_parent_size = pos_set_parent_size,
    .set_parent_configure = pos_set_parent_configure,
};

/* ---------- xdg_surface ---------- */

static void xs_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void xs_destroy_func(struct wl_resource *r) {
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    if (xds->tl_res) wl_resource_set_user_data(xds->tl_res, NULL);
    if (xds->popup_res) wl_resource_set_user_data(xds->popup_res, NULL);
    if (xds->sc && xds->sc->xds == xds) xds->sc->xds = NULL;
    free(xds);
}

static void xs_get_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id);
static void xs_get_popup(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *parent, struct wl_resource *positioner);

static void xs_set_window_geometry(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    if (w <= 0 || h <= 0) { wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SIZE, "window geometry size must be positive"); return; }
    xds->geo_x = x; xds->geo_y = y; xds->geo_w = w; xds->geo_h = h; xds->has_geo = 1;
}

static void xs_ack_configure(struct wl_client *c, struct wl_resource *r, uint32_t serial) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    if (!xds->initial_configure_sent || serial > xds->last_configure_serial) {
        wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SERIAL, "ack_configure for unknown future serial");
        return;
    }
    /* Stale serial acks are valid per spec; ignore them for mapping readiness. */
    if (serial == xds->last_configure_serial) {
        xds->last_acked_serial = serial;
    }
    if (xds->sc->server->xdg_hooks.on_toplevel_ack) {
        xds->sc->server->xdg_hooks.on_toplevel_ack(xds->sc->server->xdg_user, xds->sc->id, serial);
    }
}

static const struct xdg_surface_interface xdg_surface_impl = {
    .destroy = xs_destroy_req,
    .get_toplevel = xs_get_toplevel,
    .get_popup = xs_get_popup,
    .set_window_geometry = xs_set_window_geometry,
    .ack_configure = xs_ack_configure,
};

/* ---------- xdg_toplevel ---------- */

static void tl_destroy_func(struct wl_resource *r) {
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    xds->tl_res = NULL;
    if (xds->sc) {
        xds->sc->role = 0;
        ts_server *srv = xds->sc->server;
        if (srv->xdg_hooks.on_toplevel_destroyed) {
            srv->xdg_hooks.on_toplevel_destroyed(srv->xdg_user, xds->sc->id);
        }
    }
}

static void tl_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void tl_set_parent(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) { (void)c; (void)r; (void)p; }
static void tl_set_title(struct wl_client *c, struct wl_resource *r, const char *title) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (xds && xds->sc && xds->sc->server->xdg_hooks.on_toplevel_title) {
        xds->sc->server->xdg_hooks.on_toplevel_title(xds->sc->server->xdg_user, xds->sc->id, title ? title : "");
    }
}
static void tl_set_app_id(struct wl_client *c, struct wl_resource *r, const char *app_id) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (xds && xds->sc && xds->sc->server->xdg_hooks.on_toplevel_app_id) {
        xds->sc->server->xdg_hooks.on_toplevel_app_id(xds->sc->server->xdg_user, xds->sc->id, app_id ? app_id : "");
    }
}
static void tl_show_window_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, int32_t x, int32_t y) { (void)c;(void)r;(void)seat;(void)serial;(void)x;(void)y; }
static void tl_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial) { (void)c;(void)r;(void)seat;(void)serial; }
static void tl_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, uint32_t edges) {
    (void)c; (void)seat; (void)serial;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (xds && xds->sc && xds->sc->server->xdg_hooks.on_toplevel_resize_edge) {
        xds->sc->server->xdg_hooks.on_toplevel_resize_edge(xds->sc->server->xdg_user, xds->sc->id, edges);
    }
}
void ts_xdg_emit_state_cb(ts_surface_ctx *sc) {
    if (!sc || !sc->server || !sc->xds || !sc->server->on_xdg_state_cb) return;
    struct ts_xdg_surface *xds = sc->xds;
    sc->server->on_xdg_state_cb(sc->server->xdg_state_user, sc->id,
                                xds->maximized, xds->fullscreen,
                                xds->min_w, xds->min_h, xds->max_w, xds->max_h);
}

static void notify_state_and_fallback_cfg(struct ts_xdg_surface *xds, int32_t cfg_w, int32_t cfg_h) {
    if (!xds || !xds->sc) return;
    ts_surface_ctx *sc = xds->sc;
    ts_server *s = sc->server;
    uint32_t before_serial = xds->last_configure_serial;
    ts_xdg_emit_state_cb(sc);
    /* If Odin did not emit a configure during the callback (e.g. unmapped window), do it here. */
    if (xds->last_configure_serial == before_serial) {
        ts_xdg_send_toplevel_configure(s, sc->id, cfg_w, cfg_h, true);
    }
}

static void tl_set_max_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    if (w < 0 || h < 0 || (w != 0 && xds->pending_min_w != 0 && w < xds->pending_min_w) ||
        (h != 0 && xds->pending_min_h != 0 && h < xds->pending_min_h)) {
        wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "invalid maximum size %dx%d", w, h);
        return;
    }
    xds->pending_max_w = w;
    xds->pending_max_h = h;
}
static void tl_set_min_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    if (w < 0 || h < 0 || (w != 0 && xds->pending_max_w != 0 && w > xds->pending_max_w) ||
        (h != 0 && xds->pending_max_h != 0 && h > xds->pending_max_h)) {
        wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "invalid minimum size %dx%d", w, h);
        return;
    }
    xds->pending_min_w = w;
    xds->pending_min_h = h;
}
static void tl_set_maximized(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    xds->maximized = 1;
    xds->fullscreen = 0;
    notify_state_and_fallback_cfg(xds, s_out_w(xds), s_out_h(xds));
}
static void tl_unset_maximized(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    xds->maximized = 0;
    notify_state_and_fallback_cfg(xds, xds->sc->current_w > 0 ? xds->sc->current_w : 800,
                                  xds->sc->current_h > 0 ? xds->sc->current_h : 600);
}
static void tl_set_fullscreen(struct wl_client *c, struct wl_resource *r, struct wl_resource *output) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    if (output) {
        struct wl_client *oc = wl_resource_get_client(output);
        if (oc != c || wl_resource_instance_of(output, &wl_output_interface, NULL) == 0) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "set_fullscreen output is invalid");
            return;
        }
    }
    xds->fullscreen = 1;
    xds->maximized = 0;
    notify_state_and_fallback_cfg(xds, s_out_w(xds), s_out_h(xds));
}
static void tl_unset_fullscreen(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    xds->fullscreen = 0;
    notify_state_and_fallback_cfg(xds, xds->sc->current_w > 0 ? xds->sc->current_w : 800,
                                  xds->sc->current_h > 0 ? xds->sc->current_h : 600);
}
static void tl_set_minimized(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    if (xds->minimized) return;
    xds->minimized = 1;
    ts_server *s = xds->sc->server;
    if (s && s->on_xdg_minimized_cb) {
        s->on_xdg_minimized_cb(s->xdg_minimized_user, xds->sc->id);
    }
    if (s) ts_server_flush_clients(s);
}

void ts_xdg_set_state_cb(ts_server *s, void (*cb)(void *user, uint64_t sid, int maximized, int fullscreen,
                                                 int32_t min_w, int32_t min_h, int32_t max_w, int32_t max_h), void *user) {
    if (!s) return;
    s->on_xdg_state_cb = cb;
    s->xdg_state_user = user;
}

static void apply_double_buffered_hints(struct ts_xdg_surface *xds) {
    if (!xds) return;
    int changed = (xds->min_w != xds->pending_min_w || xds->min_h != xds->pending_min_h ||
                   xds->max_w != xds->pending_max_w || xds->max_h != xds->pending_max_h);
    xds->min_w = xds->pending_min_w;
    xds->min_h = xds->pending_min_h;
    xds->max_w = xds->pending_max_w;
    xds->max_h = xds->pending_max_h;
    if (changed) ts_xdg_emit_state_cb(xds->sc);
}

void ts_xdg_set_toplevel_bounds_state(ts_server *s, uint64_t surface_id, int32_t maximized, int32_t fullscreen) {
    ts_surface_ctx *sc = s ? ts_server_find_surface(s, surface_id) : NULL;
    if (!sc || !sc->xds) return;
    sc->xds->maximized = maximized != 0 ? 1 : 0;
    sc->xds->fullscreen = fullscreen != 0 ? 1 : 0;
}

void ts_xdg_set_minimized_cb(ts_server *s, void (*cb)(void *user, uint64_t sid), void *user) {
    if (!s) return;
    s->on_xdg_minimized_cb = cb;
    s->xdg_minimized_user = user;
}

void ts_xdg_clear_minimized_flag(ts_server *s, uint64_t surface_id) {
    ts_surface_ctx *sc = s ? ts_server_find_surface(s, surface_id) : NULL;
    if (sc && sc->xds) sc->xds->minimized = 0;
}

static const struct xdg_toplevel_interface xdg_toplevel_impl = {
    .destroy = tl_destroy_req,
    .set_parent = tl_set_parent,
    .set_title = tl_set_title,
    .set_app_id = tl_set_app_id,
    .show_window_menu = tl_show_window_menu,
    .move = tl_move,
    .resize = tl_resize,
    .set_max_size = tl_set_max_size,
    .set_min_size = tl_set_min_size,
    .set_maximized = tl_set_maximized,
    .unset_maximized = tl_unset_maximized,
    .set_fullscreen = tl_set_fullscreen,
    .unset_fullscreen = tl_unset_fullscreen,
    .set_minimized = tl_set_minimized,
};

static void xs_get_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    if (xds->sc->role != 0 || xds->tl_res || xds->popup_res) {
        wl_resource_post_error(r, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "surface already has a role");
        return;
    }
    uint32_t ver = wl_resource_get_version(r);
    struct wl_resource *tr = wl_resource_create(c, &xdg_toplevel_interface, ver, id);
    if (!tr) return;
    wl_resource_set_implementation(tr, &xdg_toplevel_impl, xds, tl_destroy_func);
    xds->tl_res = tr;
    xds->role_top = 1;
    xds->sc->role = 1;

    if (xds->sc->server->hooks.on_surface_created) {
        xds->sc->server->hooks.on_surface_created(xds->sc->server->user, xds->sc->id);
    }
    if (xds->sc->server->xdg_hooks.on_toplevel_created) {
        xds->sc->server->xdg_hooks.on_toplevel_created(xds->sc->server->xdg_user, xds->sc->id);
    }
}

/* ---------- xdg_popup ---------- */

static void pop_destroy_func(struct wl_resource *r) {
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds) return;
    xds->popup_res = NULL;
    if (xds->sc) {
        xds->sc->role = 0;
        ts_server *srv = xds->sc->server;
        if (srv->xdg_hooks.on_popup_destroyed) {
            srv->xdg_hooks.on_popup_destroyed(srv->xdg_user, xds->sc->id);
        }
    }
}

static void pop_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static bool g_popup_grabbed = false;
static void pop_grab(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial) {
    (void)c; (void)r; (void)seat; (void)serial;
    g_popup_grabbed = true;
}
void ts_xdg_dismiss_popups(ts_server *s) {
    if (!s) return;
    g_popup_grabbed = false;
    ts_surface_ctx *sc;
    // Iterate over snapshot of surface ids to avoid use-after-free while callbacks run
    uint64_t ids[64];
    int n = 0;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (n < 64 && sc->xds && sc->xds->popup_res) ids[n++] = sc->id;
    }
    for (int i = 0; i < n; i++) {
        ts_surface_ctx *psc = ts_server_find_surface(s, ids[i]);
        if (psc && psc->xds && psc->xds->popup_res) {
            xdg_popup_send_popup_done(psc->xds->popup_res);
        }
    }
    ts_server_flush_clients(s);
}
static void pop_reposition(struct wl_client *c, struct wl_resource *r, struct wl_resource *positioner, uint32_t token) {
    (void)c;
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    struct positioner_ctx *pc = positioner ? wl_resource_get_user_data(positioner) : NULL;
    if (!xds || !pc || !xds->sc) return;
    int32_t x, y, w, h;
    int32_t pw = xds->sc->popup_parent ? xds->sc->popup_parent->current_w : 1280;
    int32_t ph = xds->sc->popup_parent ? xds->sc->popup_parent->current_h : 720;
    if (ts_positioner_compute(pc->size_wh, pc->anchor_xywh, pc->anchor, pc->gravity, pc->adj,
                              pc->offset_x, pc->offset_y, pw, ph,
                              &x, &y, &w, &h) == 0) {
        ts_xdg_send_popup_configure(xds->sc->server, xds->sc->id, x, y, w, h);
        if (xds->sc->server->xdg_hooks.on_popup_repositioned) {
            xds->sc->server->xdg_hooks.on_popup_repositioned(xds->sc->server->xdg_user, xds->sc->id, x, y, w, h);
        }
        if (wl_resource_get_version(r) >= 3) xdg_popup_send_repositioned(r, token);
    }
}

static const struct xdg_popup_interface xdg_popup_impl = {
    .destroy = pop_destroy_req,
    .grab = pop_grab,
    .reposition = pop_reposition,
};

static void xs_get_popup(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *parent, struct wl_resource *positioner) {
    struct ts_xdg_surface *xds = wl_resource_get_user_data(r);
    if (!xds || !xds->sc) return;
    if (xds->sc->role != 0 || xds->tl_res || xds->popup_res) {
        wl_resource_post_error(r, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "surface already has a role");
        return;
    }
    struct ts_xdg_surface *pxds = parent ? wl_resource_get_user_data(parent) : NULL;
    if (!pxds || !pxds->sc || !positioner) {
        wl_resource_post_error(r, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT, "popup requires valid parent and positioner");
        return;
    }
    uint32_t ver = wl_resource_get_version(r);
    struct wl_resource *pr = wl_resource_create(c, &xdg_popup_interface, ver, id);
    if (!pr) return;
    wl_resource_set_implementation(pr, &xdg_popup_impl, xds, pop_destroy_func);
    xds->popup_res = pr;
    xds->role_top = 0;
    xds->sc->role = 2;
    xds->sc->popup_parent = pxds->sc;

    struct positioner_ctx *pc = wl_resource_get_user_data(positioner);
    int32_t x = 0, y = 0, w = 200, h = 100;
    if (pc) {
        ts_positioner_compute(pc->size_wh, pc->anchor_xywh, pc->anchor, pc->gravity, pc->adj,
                              pc->offset_x, pc->offset_y, pxds->sc->current_w, pxds->sc->current_h, &x, &y, &w, &h);
    }
    xds->configure_w = w; xds->configure_h = h;
    xdg_popup_send_configure(pr, x, y, w, h);
    uint32_t serial = wl_display_next_serial(xds->sc->server->display);
    xds->last_configure_serial = serial;
    xds->initial_configure_sent = 1;
    xdg_surface_send_configure(xds->xs_res, serial);

    if (xds->sc->server->xdg_hooks.on_popup_created) {
        xds->sc->server->xdg_hooks.on_popup_created(xds->sc->server->xdg_user, xds->sc->id, pxds->sc->id, x, y, w, h);
    }
    ts_server_flush_clients(xds->sc->server);
}

/* ---------- xdg_wm_base ---------- */

struct wm_base_client_real {
    struct wl_list link;
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    uint32_t last_ping_serial;
    uint64_t ping_sent_ms;
    bool awaiting_pong;
};

static void wm_base_client_free(struct wl_listener *l, void *data) {
    (void)data;
    struct wm_base_client_real *wc = wl_container_of(l, wc, destroy_listener);
    wl_list_remove(&wc->link);
    free(wc);
}

static void wm_base_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void wm_base_create_positioner(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    uint32_t ver = wl_resource_get_version(r);
    struct wl_resource *pr = wl_resource_create(c, &xdg_positioner_interface, ver, id);
    if (!pr) return;
    struct positioner_ctx *pc = calloc(1, sizeof(*pc));
    if (!pc) { wl_resource_destroy(pr); return; }
    pc->size_wh[0] = 100; pc->size_wh[1] = 100;
    ts_server *srv = wl_resource_get_user_data(r);
    pc->parent_w = srv && srv->out_w > 0 ? srv->out_w : 1280; pc->parent_h = srv && srv->out_h > 0 ? srv->out_h : 720;
    wl_resource_set_implementation(pr, &positioner_impl, pc, pos_destroy_func);
}

static void get_xdg_surface(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
    ts_server *srv = wl_resource_get_user_data(r);
    ts_surface_ctx *sc = ts_server_find_surface_by_wl(srv, surface);
    if (!sc) {
        wl_client_post_implementation_error(c, "xdg_surface on unknown wl_surface");
        return;
    }
    if (sc->xds || sc->role != 0) {
        wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "wl_surface already has xdg_surface or another role");
        return;
    }
    uint32_t ver = wl_resource_get_version(r);
    struct wl_resource *xr = wl_resource_create(c, &xdg_surface_interface, ver, id);
    if (!xr) return;
    struct ts_xdg_surface *xds = calloc(1, sizeof(*xds));
    if (!xds) { wl_resource_destroy(xr); return; }
    xds->xs_res = xr;
    xds->sc = sc;
    sc->xds = xds;
    wl_resource_set_implementation(xr, &xdg_surface_impl, xds, xs_destroy_func);
}

static void wm_base_pong(struct wl_client *c, struct wl_resource *r, uint32_t serial) {
    (void)r;
    struct wm_base_client_real *wc;
    wl_list_for_each(wc, &g_wm_base_clients, link) {
        if (wl_resource_get_client(wc->res) == c && wc->awaiting_pong && wc->last_ping_serial == serial) {
            wc->awaiting_pong = false;
        }
    }
}

static const struct xdg_wm_base_interface wm_base_impl = {
    .destroy = wm_base_destroy,
    .create_positioner = wm_base_create_positioner,
    .get_xdg_surface = get_xdg_surface,
    .pong = wm_base_pong,
};

static void wm_base_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *srv = (ts_server *)data;
    uint32_t v = version < 5 ? version : 5;
    struct wl_resource *r = wl_resource_create(client, &xdg_wm_base_interface, v, id);
    if (!r) return;
    struct wm_base_client_real *wc = calloc(1, sizeof(*wc));
    if (!wc) { wl_resource_destroy(r); return; }
    wc->res = r;
    if (!g_wm_base_clients_init) { wl_list_init(&g_wm_base_clients); g_wm_base_clients_init = true; }
    wl_list_init(&wc->link);
    wl_list_insert_list(&g_wm_base_clients, &wc->link);
    wc->destroy_listener.notify = wm_base_client_free;
    wl_resource_add_destroy_listener(r, &wc->destroy_listener);
    wl_resource_set_implementation(r, &wm_base_impl, srv, NULL);
}

/* ---------- xdg-decoration ---------- */

static void deco_mgr_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void deco_obj_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void deco_set_mode(struct wl_client *c, struct wl_resource *r, uint32_t mode) {
    (void)c; (void)mode;
    zxdg_toplevel_decoration_v1_send_configure(r, XDG_DECO_MODE_CLIENT_SIDE);
}
static void deco_unset_mode(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    zxdg_toplevel_decoration_v1_send_configure(r, XDG_DECO_MODE_CLIENT_SIDE);
}
static const struct zxdg_toplevel_decoration_v1_interface deco_obj_impl = {
    .destroy = deco_obj_destroy,
    .set_mode = deco_set_mode,
    .unset_mode = deco_unset_mode,
};
static void deco_mgr_get_toplevel_decoration(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *toplevel) {
    (void)toplevel;
    struct wl_resource *dr = wl_resource_create(c, &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(r), id);
    if (!dr) return;
    wl_resource_set_implementation(dr, &deco_obj_impl, NULL, NULL);
    zxdg_toplevel_decoration_v1_send_configure(dr, XDG_DECO_MODE_CLIENT_SIDE);
}
static const struct zxdg_decoration_manager_v1_interface deco_mgr_impl = {
    .destroy = deco_mgr_destroy,
    .get_toplevel_decoration = deco_mgr_get_toplevel_decoration,
};
static void deco_mgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data; (void)version;
    struct wl_resource *r = wl_resource_create(client, &zxdg_decoration_manager_v1_interface, 1, id);
    if (!r) return;
    wl_resource_set_implementation(r, &deco_mgr_impl, NULL, NULL);
}

/* ---------- Public glue ---------- */

int ts_xdg_init(ts_server *s) {
    if (!s) return -1;
    if (!g_wm_base_clients_init) { wl_list_init(&g_wm_base_clients); g_wm_base_clients_init = true; }
    s->g_xdg_wm_base = wl_global_create(s->display, &xdg_wm_base_interface, 5, s, wm_base_bind);
    s->g_xdg_decoration = wl_global_create(s->display, &zxdg_decoration_manager_v1_interface, 1, NULL, deco_mgr_bind);
    return (s->g_xdg_wm_base && s->g_xdg_decoration) ? 0 : -1;
}

int ts_xdg_send_toplevel_configure(ts_server *s, uint64_t surface_id, int32_t w, int32_t h, bool activated) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || !sc->xds || !sc->xds->tl_res || !sc->xds->xs_res) return -1;
    struct ts_xdg_surface *xds = sc->xds;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    uint32_t st_full = XDG_TOPLEVEL_STATE_FULLSCREEN;
    uint32_t st_max = XDG_TOPLEVEL_STATE_MAXIMIZED;
    uint32_t st_tile_l = XDG_TOPLEVEL_STATE_TILED_LEFT;
    uint32_t st_tile_r = XDG_TOPLEVEL_STATE_TILED_RIGHT;
    uint32_t st_tile_t = XDG_TOPLEVEL_STATE_TILED_TOP;
    uint32_t st_tile_b = XDG_TOPLEVEL_STATE_TILED_BOTTOM;
    uint32_t state_mask = 0;
    if (xds->fullscreen) state_mask |= (1u << st_full);
    else if (xds->maximized) state_mask |= (1u << st_max);
    else state_mask |= (1u << st_tile_l) | (1u << st_tile_r) | (1u << st_tile_t) | (1u << st_tile_b);
    if (activated) state_mask |= (1u << XDG_TOPLEVEL_STATE_ACTIVATED);

    /* Avoid re-sending an identical pending configure before the client acked it. */
    if (xds->initial_configure_sent && xds->last_acked_serial != xds->last_configure_serial &&
        xds->configure_w == w && xds->configure_h == h && xds->last_configure_states == state_mask) {
        return 0;
    }

    struct wl_array states;
    wl_array_init(&states);
    if (xds->fullscreen) {
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_full, sizeof(uint32_t));
    } else if (xds->maximized) {
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_max, sizeof(uint32_t));
    } else {
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_tile_l, sizeof(uint32_t));
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_tile_r, sizeof(uint32_t));
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_tile_t, sizeof(uint32_t));
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_tile_b, sizeof(uint32_t));
    }
    if (activated) {
        uint32_t st_act = XDG_TOPLEVEL_STATE_ACTIVATED;
        memcpy(wl_array_add(&states, sizeof(uint32_t)), &st_act, sizeof(uint32_t));
    }
    xdg_toplevel_send_configure(xds->tl_res, w, h, &states);
    wl_array_release(&states);

    uint32_t serial = wl_display_next_serial(s->display);
    xds->last_configure_serial = serial;
    xds->configure_w = w;
    xds->configure_h = h;
    xds->last_configure_states = state_mask;
    xds->initial_configure_sent = 1;
    xdg_surface_send_configure(xds->xs_res, serial);

    if (s->xdg_hooks.on_toplevel_configured) {
        s->xdg_hooks.on_toplevel_configured(s->xdg_user, surface_id, serial, w, h);
    }
    ts_server_flush_clients(s);
    return 0;
}

void ts_xdg_send_toplevel_close(ts_server *s, uint64_t surface_id) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || !sc->xds || !sc->xds->tl_res) return;
    xdg_toplevel_send_close(sc->xds->tl_res);
    ts_server_flush_clients(s);
}

int ts_xdg_send_popup_configure(ts_server *s, uint64_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    if (!sc || !sc->xds || !sc->xds->popup_res || !sc->xds->xs_res) return -1;
    xdg_popup_send_configure(sc->xds->popup_res, x, y, w, h);
    uint32_t serial = wl_display_next_serial(s->display);
    sc->xds->last_configure_serial = serial;
    sc->xds->initial_configure_sent = 1;
    xdg_surface_send_configure(sc->xds->xs_res, serial);
    ts_server_flush_clients(s);
    return 0;
}

int ts_xdg_on_surface_commit(ts_surface_ctx *sc) {
    if (!sc) return 1;
    if (!sc->xds) {
        if (sc->has_buffer && sc->role == 0) {
            wl_resource_post_error(sc->wl_res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer committed before setting role");
            return 1;
        }
        /* Layer-shell or cursor/other role: accept buffer (layer ack checked in main loop commit) */
        return 0;
    }
    struct ts_xdg_surface *xds = sc->xds;
    apply_double_buffered_hints(xds);
    if (!xds->initial_configure_sent) {
        if (xds->tl_res) {
            int32_t cw = xds->configure_w > 0 ? xds->configure_w : (sc->pending_w > 0 ? sc->pending_w : 800);
            int32_t ch = xds->configure_h > 0 ? xds->configure_h : (sc->pending_h > 0 ? sc->pending_h : 600);
            ts_xdg_send_toplevel_configure(sc->server, sc->id, cw, ch, true);
        }
        if (sc->has_buffer) {
            if (sc->pending_buffer) wl_buffer_send_release(sc->pending_buffer);
            sc->pending_buffer = NULL;
            sc->has_buffer = 0;
            return 1;
        }
        return 0;
    }

    /* Never drop client buffers on unacked configure serials: clients are allowed to
       commit buffers in response to older configure serials (xdg-shell protocol).
       Dropping them without frame callbacks stalls clients (e.g. foot) permanently.
       Accept the committed buffer and let the next configure cycle converge. */
    (void)sc;
    return 0;
}

void ts_xdg_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->xds) return;
    /* xs_destroy_func owns freeing xds; detach sc back-pointer only. */
    sc->xds->sc = NULL;
    sc->xds = NULL;
}

void ts_xdg_tick_pings(ts_server *s, uint64_t now_ms) {
    struct wm_base_client_real *wc;
    wl_list_for_each(wc, &g_wm_base_clients, link) {
        if (!wc->awaiting_pong) {
            if (wc->ping_sent_ms == 0 || now_ms - wc->ping_sent_ms > 10000) {
                uint32_t serial = wl_display_next_serial(s->display);
                xdg_wm_base_send_ping(wc->res, serial);
                wc->last_ping_serial = serial;
                wc->ping_sent_ms = now_ms;
                wc->awaiting_pong = true;
            }
        } else if (now_ms > wc->ping_sent_ms && now_ms - wc->ping_sent_ms > 5000) {
            /* Disconnect only this client; resource destroy runs wm_base_client_free. */
            struct wl_client *c = wl_resource_get_client(wc->res);
            wl_client_destroy(c);
        }
    }
    ts_server_flush_clients(s);
}
