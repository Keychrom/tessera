/* M9: wp_fractional_scale_manager_v1 (fractional-scale-v1 v1) shim.
 *
 * preferred_scale is the numerator of a fraction with denominator 120 (120 = 1.0x).
 * Surfaces using fractional scale leave wl_surface.buffer_scale at 1 and attach a
 * buffer sized logical * preferred_scale / 120 and sets wp_viewport destination
 * to the logical size (buffer_scale stays 1).
 */
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "fractional-scale-v1-server-protocol.h"

#include <stdio.h>

static void frac_surf_handle_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const struct wp_fractional_scale_v1_interface frac_surf_impl = {
    .destroy = frac_surf_handle_destroy,
};

static void frac_surf_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    ts_surface_ctx *sc = wl_container_of(l, sc, frac_scale_listener);
    sc->frac_scale_res = NULL;
    sc->use_fractional_scale = 0;
    sc->frac_scale_120 = 0;
}

static void frac_mgr_handle_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void frac_mgr_get_scale(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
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
    if (sc->frac_scale_res != NULL) {
        wl_resource_post_error(r, WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS,
                               "wl_surface already has a wp_fractional_scale_v1 object");
        return;
    }

    struct wl_resource *fr = wl_resource_create(c, &wp_fractional_scale_v1_interface, 1, id);
    if (!fr) {
        wl_client_post_no_memory(c);
        return;
    }
    wl_resource_set_implementation(fr, &frac_surf_impl, sc, NULL);
    sc->frac_scale_res = fr;
    sc->use_fractional_scale = 1;
    sc->frac_scale_120 = s->preferred_frac_120 > 0 ? s->preferred_frac_120 : 120;

    sc->frac_scale_listener.notify = frac_surf_on_destroy;
    wl_resource_add_destroy_listener(fr, &sc->frac_scale_listener);

    uint32_t pref = sc->frac_scale_120;
    wp_fractional_scale_v1_send_preferred_scale(fr, pref);
    fprintf(stderr, "[fractional-scale] preferred_scale sent: %u/120 (%.2fx)\n", pref, pref / 120.0);
    ts_server_flush_clients(s);
}

static const struct wp_fractional_scale_manager_v1_interface frac_mgr_impl = {
    .destroy = frac_mgr_handle_destroy,
    .get_fractional_scale = frac_mgr_get_scale,
};

static void frac_mgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version > 1 ? 1 : version;
    struct wl_resource *r = wl_resource_create(client, &wp_fractional_scale_manager_v1_interface, v, id);
    if (r) wl_resource_set_implementation(r, &frac_mgr_impl, data, NULL);
}

void ts_scale_broadcast_preferred(ts_server *s, uint32_t frac120) {
    if (!s) return;
    uint32_t pref = frac120 > 0 ? frac120 : 120;
    ts_surface_ctx *sc;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (sc->frac_scale_res) {
            sc->frac_scale_120 = pref;
            wp_fractional_scale_v1_send_preferred_scale(sc->frac_scale_res, pref);
        }
    }
    ts_server_flush_clients(s);
}

int ts_scale_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_frac_scale = wl_global_create(s->display, &wp_fractional_scale_manager_v1_interface, 1, s, frac_mgr_bind);
    return s->g_frac_scale ? 0 : -1;
}

void ts_scale_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->frac_scale_res) return;
    struct wl_resource *r = sc->frac_scale_res;
    sc->frac_scale_res = NULL; /* listener also clears, prevents re-entry issues */
    wl_resource_destroy(r);
}
