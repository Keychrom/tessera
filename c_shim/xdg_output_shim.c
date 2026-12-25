/* zxdg_output_manager_v1 (xdg-output-unstable-v1) — desktop output layout info for GTK/waybar. */
#include "shim_internal.h"
#include "xdg-output-server-protocol.h"
#include <stdlib.h>

struct xdg_out_state {
    struct wl_resource *xdg_res;
    struct wl_listener output_destroy;
    struct wl_resource *wl_output;
    ts_server *srv;
};

static void send_xdg_output_info(struct xdg_out_state *xo) {
    if (!xo || !xo->xdg_res) return;
    zxdg_output_v1_send_logical_position(xo->xdg_res, 0, 0);
    zxdg_output_v1_send_logical_size(xo->xdg_res, xo->srv->out_w > 0 ? xo->srv->out_w : 1280, xo->srv->out_h > 0 ? xo->srv->out_h : 720);
    uint32_t ver = wl_resource_get_version(xo->xdg_res);
    if (ver >= 2) {
        zxdg_output_v1_send_name(xo->xdg_res, "tessera");
        if (ver >= 3)         zxdg_output_v1_send_description(xo->xdg_res, "tessera virtual output");
    }
    /* Since version 3, clients use wl_output.done instead of zxdg_output_v1.done. */
    if (ver < 3) zxdg_output_v1_send_done(xo->xdg_res);
}

static void xdg_output_destroy_req(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const struct zxdg_output_v1_interface xdg_out_impl = {
    .destroy = xdg_output_destroy_req,
};

static void on_wl_output_gone(struct wl_listener *l, void *data) {
    (void)data;
    struct xdg_out_state *xo = wl_container_of(l, xo, output_destroy);
    xo->wl_output = NULL;
    if (xo->xdg_res) wl_resource_destroy(xo->xdg_res);
}

static void xo_on_destroy(struct wl_resource *r) {
    struct xdg_out_state *xo = wl_resource_get_user_data(r);
    if (!xo) return;
    if (xo->wl_output) wl_list_remove(&xo->output_destroy.link);
    free(xo);
}

static void xom_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void xom_get_xdg_output(struct wl_client *client, struct wl_resource *mgr, uint32_t id, struct wl_resource *out_res) {
    ts_server *srv = wl_resource_get_user_data(mgr);
    uint32_t v = wl_resource_get_version(mgr);
    struct wl_resource *r = wl_resource_create(client, &zxdg_output_v1_interface, v, id);
    if (!r) return;
    struct xdg_out_state *xo = calloc(1, sizeof(*xo));
    if (!xo) { wl_resource_destroy(r); return; }
    xo->xdg_res = r;
    xo->wl_output = out_res;
    xo->srv = srv;
    wl_resource_set_implementation(r, &xdg_out_impl, xo, xo_on_destroy);
    xo->output_destroy.notify = on_wl_output_gone;
    wl_resource_add_destroy_listener(out_res, &xo->output_destroy);

    send_xdg_output_info(xo);
    ts_server_flush_clients(srv);
}

static const struct zxdg_output_manager_v1_interface xom_impl = {
    .destroy = xom_destroy,
    .get_xdg_output = xom_get_xdg_output,
};

static void xom_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version < 3 ? version : 3;
    struct wl_resource *r = wl_resource_create(client, &zxdg_output_manager_v1_interface, v, id);
    if (r) wl_resource_set_implementation(r, &xom_impl, data, NULL);
}

int ts_xdg_output_init(ts_server *s) {
    if (!s) return -1;
    struct wl_global *g = wl_global_create(s->display, &zxdg_output_manager_v1_interface, 3, s, xom_bind);
    return g ? 0 : -1;
}
