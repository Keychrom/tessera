/* M9: wp_presentation (presentation-time v2, running at advertised version 2) shim.
 *
 * Per protocol, presentation feedback objects carry no client requests and are
 * destroyed by the compositor after delivering presented() or discarded().
 */
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "presentation-time-server-protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct ts_present_fb {
    struct wl_list link;
    struct wl_resource *res;
};

static void fb_dtor(struct wl_resource *r) {
    struct ts_present_fb *fb = (struct ts_present_fb *)wl_resource_get_user_data(r);
    if (!fb) return;
    wl_list_remove(&fb->link);
    wl_list_init(&fb->link);
    free(fb);
}

static void pres_req_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void pres_req_feedback(struct wl_client *c, struct wl_resource *r,
                              struct wl_resource *surface, uint32_t callback_id) {
    (void)c;
    ts_server *s = (ts_server *)wl_resource_get_user_data(r);
    if (!s || !surface) return;
    ts_surface_ctx *sc = ts_server_find_surface_by_wl(s, surface);
    if (!sc || wl_resource_get_client(surface) != wl_resource_get_client(r)) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "feedback target is not a valid client surface");
        return;
    }

    uint32_t ver = wl_resource_get_version(r);
    if (ver > 2) ver = 2;
    struct wl_resource *fr = wl_resource_create(wl_resource_get_client(r), &wp_presentation_feedback_interface, ver, callback_id);
    struct ts_present_fb *fb = (struct ts_present_fb *)calloc(1, sizeof(*fb));
    if (!fr || !fb) {
        if (fr) wl_resource_destroy(fr);
        free(fb);
        wl_client_post_no_memory(wl_resource_get_client(r));
        return;
    }
    fb->res = fr;
    wl_list_init(&fb->link);
    wl_list_insert(&sc->present_fbs, &fb->link);
    wl_resource_set_implementation(fr, NULL, fb, fb_dtor);
    s->present_feedback_total++;
    ts_server_flush_clients(s);
}

static const struct wp_presentation_interface pres_impl = {
    .destroy = pres_req_destroy,
    .feedback = pres_req_feedback,
};

static void pres_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version > 2 ? 2 : version;
    struct wl_resource *r = wl_resource_create(client, &wp_presentation_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &pres_impl, data, NULL);
    /* CLOCK_MONOTONIC presentation clock domain. */
    wp_presentation_send_clock_id(r, (uint32_t)CLOCK_MONOTONIC);
}

int ts_presentation_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_presentation = wl_global_create(s->display, &wp_presentation_interface, 2, s, pres_bind);
    return s->g_presentation ? 0 : -1;
}

static void discard_and_count(ts_server *s, struct wl_list *list) {
    int n = 0;
    struct ts_present_fb *fb, *tmp;
    wl_list_for_each_safe(fb, tmp, list, link) {
        struct wl_resource *res = fb->res;
        n++;
        wp_presentation_feedback_send_discarded(res);
        wl_resource_destroy(res);
    }
    wl_list_init(list);
    if (s) s->present_discarded_total += n;
}

void ts_presentation_on_commit(ts_surface_ctx *sc, int has_buffer) {
    if (!sc || !sc->server) return;
    ts_server *s = sc->server;
    if (!has_buffer) {
        /* Null buffer / unmapped submission: pending content is never shown. */
        discard_and_count(s, &sc->present_fbs);
        discard_and_count(s, &sc->present_inflight);
        return;
    }
    /* A newer content submission replaces an unpresented older submission. */
    if (!wl_list_empty(&sc->present_inflight)) {
        discard_and_count(s, &sc->present_inflight);
    }
    struct ts_present_fb *fb, *tmp;
    wl_list_for_each_safe(fb, tmp, &sc->present_fbs, link) {
        wl_list_remove(&fb->link);
        wl_list_insert(&sc->present_inflight, &fb->link);
    }
}

void ts_presentation_after_present(ts_server *s) {
    if (!s || !s->display) return;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return;
    uint64_t sec = (uint64_t)ts.tv_sec;
    uint32_t nsec_v = (uint32_t)ts.tv_nsec;
    if (s->last_vblank_ns != 0) {
        sec = s->last_vblank_ns / 1000000000ULL;
        nsec_v = (uint32_t)(s->last_vblank_ns % 1000000000ULL);
        s->last_vblank_ns = 0;
    }
    uint32_t sec_hi = (uint32_t)(sec >> 32);
    uint32_t sec_lo = (uint32_t)(sec & 0xffffffffu);
    uint32_t nsec = nsec_v;
    uint64_t rns64 = s->refresh_ns > 0 ? s->refresh_ns : 16666667ULL;
    uint32_t refresh_ns = rns64 > 0xffffffffULL ? 0xffffffffu : (uint32_t)rns64;

    int delivered = 0;
    ts_surface_ctx *sc;
    wl_list_for_each(sc, &s->surfaces, link) {
        if (wl_list_empty(&sc->present_inflight)) continue;
        s->present_seq++;
        uint32_t seq_hi = (uint32_t)(s->present_seq >> 32);
        uint32_t seq_lo = (uint32_t)(s->present_seq & 0xffffffffu);
        struct ts_present_fb *fb, *tmp;
        wl_list_for_each_safe(fb, tmp, &sc->present_inflight, link) {
            struct wl_resource *res = fb->res;
            ts_server_send_presentation_sync_outputs(s, res);
            wp_presentation_feedback_send_presented(res, sec_hi, sec_lo, nsec, refresh_ns, seq_hi, seq_lo,
                                                    WP_PRESENTATION_FEEDBACK_KIND_VSYNC);
            s->present_presented_total++;
            delivered++;
            wl_resource_destroy(res);
        }
    }
    if (delivered > 0) ts_server_flush_clients(s);
}

void ts_presentation_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->server) return;
    discard_and_count(sc->server, &sc->present_fbs);
    discard_and_count(sc->server, &sc->present_inflight);
}

int ts_presentation_feedback_count(ts_server *s) { return s ? s->present_feedback_total : 0; }
int ts_presentation_presented_count(ts_server *s) { return s ? s->present_presented_total : 0; }
int ts_presentation_discarded_count(ts_server *s) { return s ? s->present_discarded_total : 0; }
