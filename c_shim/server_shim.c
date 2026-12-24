#define _POSIX_C_SOURCE 200809L
#include "server_shim.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#define TESSERA_COMPOSITOR_VERSION 4
#define TESSERA_OUTPUT_VERSION 3

typedef struct surface_ctx {
    struct wl_listener destroy_listener;
    uint64_t id;
    int32_t pending_w;
    int32_t pending_h;
    struct wl_resource **frame_cbs;
    size_t frame_len;
    size_t frame_cap;
    ts_server *server;
} surface_ctx;

struct ts_server {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wl_global *g_compositor;
    struct wl_global *g_output;
    ts_surface_hooks hooks;
    void *user;
    uint64_t next_surface_id;
};

static uint32_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(((uint64_t)ts.tv_sec * 1000u) + (uint64_t)ts.tv_nsec / 1000000u);
}

static surface_ctx *get_sctx(struct wl_resource *r) {
    return (surface_ctx *)wl_resource_get_user_data(r);
}

static void flush_frame_callbacks(surface_ctx *sc) {
    uint32_t now = monotonic_ms();
    for (size_t i = 0; i < sc->frame_len; i++) {
        wl_callback_send_done(sc->frame_cbs[i], now);
        wl_resource_destroy(sc->frame_cbs[i]);
    }
    sc->frame_len = 0;
}

static void sctx_free(surface_ctx *sc) {
    if (!sc) return;
    flush_frame_callbacks(sc);
    free(sc->frame_cbs);
    free(sc);
}

static void surface_handle_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void surface_handle_attach(struct wl_client *client, struct wl_resource *r,
                                  struct wl_resource *buffer, int32_t x, int32_t y) {
    (void)client;
    (void)x;
    (void)y;
    surface_ctx *sc = get_sctx(r);
    if (!sc) return;
    if (buffer) {
        int32_t w = wl_buffer_get_width(buffer);
        int32_t h = wl_buffer_get_height(buffer);
        if (w > 0 && h > 0 && w <= 16384 && h <= 16384) {
            sc->pending_w = w;
            sc->pending_h = h;
        }
        wl_buffer_send_release(buffer);
    }
}

static void surface_handle_damage(struct wl_client *client, struct wl_resource *r,
                                  int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static void surface_handle_frame(struct wl_client *client, struct wl_resource *r,
                                 uint32_t callback) {
    surface_ctx *sc = get_sctx(r);
    struct wl_resource *cb = wl_resource_create(client, &wl_callback_interface, 1, callback);
    if (!sc || !cb) {
        if (cb) wl_resource_destroy(cb);
        return;
    }
    if (sc->frame_len == sc->frame_cap) {
        size_t ncap = sc->frame_cap ? sc->frame_cap * 2 : 8;
        struct wl_resource **next = (struct wl_resource **)realloc(sc->frame_cbs, ncap * sizeof(*next));
        if (!next) {
            wl_resource_destroy(cb);
            return;
        }
        sc->frame_cbs = next;
        sc->frame_cap = ncap;
    }
    sc->frame_cbs[sc->frame_len++] = cb;
}

static void surface_handle_set_region(struct wl_client *client, struct wl_resource *r,
                                      struct wl_resource *region) {
    (void)client; (void)r; (void)region;
}

static void surface_handle_offset(struct wl_client *client, struct wl_resource *r,
                                  int32_t dx, int32_t dy) {
    (void)client; (void)r; (void)dx; (void)dy;
}

static void surface_handle_commit(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    surface_ctx *sc = get_sctx(r);
    if (!sc) return;
    if (sc->server->hooks.on_surface_committed) {
        sc->server->hooks.on_surface_committed(sc->server->user, sc->id, sc->pending_w, sc->pending_h);
    }
    flush_frame_callbacks(sc);
}

static void surface_handle_set_buffer_transform(struct wl_client *client, struct wl_resource *r,
                                                int32_t transform) {
    (void)client; (void)r; (void)transform;
}

static void surface_handle_set_buffer_scale(struct wl_client *client, struct wl_resource *r,
                                            int32_t scale) {
    (void)client; (void)r; (void)scale;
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
    surface_ctx *sc = wl_container_of(l, sc, destroy_listener);
    ts_server *srv = sc->server;
    if (srv && srv->hooks.on_surface_destroyed) {
        srv->hooks.on_surface_destroyed(srv->user, sc->id);
    }
    sctx_free(sc);
}

static void compositor_create_surface(struct wl_client *client, struct wl_resource *cr, uint32_t id) {
    ts_server *srv = (ts_server *)wl_resource_get_user_data(cr);
    surface_ctx *sc = (surface_ctx *)calloc(1, sizeof(*sc));
    if (!srv || !sc) {
        if (sc) free(sc);
        wl_client_post_implementation_error(client, "out of memory");
        return;
    }
    struct wl_resource *sr = wl_resource_create(client, &wl_surface_interface, 4, id);
    if (!sr) {
        free(sc);
        wl_client_post_implementation_error(client, "cannot create wl_surface");
        return;
    }
    sc->id = ++srv->next_surface_id;
    sc->server = srv;
    wl_resource_set_implementation(sr, &surface_impl, sc, NULL);
    sc->destroy_listener.notify = surface_on_destroy;
    wl_resource_add_destroy_listener(sr, &sc->destroy_listener);

    if (srv->hooks.on_surface_created) {
        srv->hooks.on_surface_created(srv->user, sc->id);
    }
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
    struct wl_resource *rr = wl_resource_create(client, &wl_region_interface, 4, id);
    if (!rr) return;
    /* Geometry operations are ignored in M0; required handlers must still exist. */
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
    (void)version;
    struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface,
                                               TESSERA_COMPOSITOR_VERSION, id);
    if (!r) return;
    wl_resource_set_implementation(r, &compositor_impl, data, NULL);
}

static void output_release(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct wl_output_interface output_impl = {
    .release = output_release,
};

static void output_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    uint32_t v = version < TESSERA_OUTPUT_VERSION ? version : TESSERA_OUTPUT_VERSION;
    struct wl_resource *r = wl_resource_create(client, &wl_output_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &output_impl, NULL, NULL);
    wl_output_send_geometry(r, 0, 0, 340, 190, WL_OUTPUT_SUBPIXEL_UNKNOWN, "tessera", "virtual", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, 1280, 720, 60000);
    if (v >= 2) wl_output_send_scale(r, 1);
    wl_output_send_done(r);
}

ts_server *ts_server_create(const char *socket_name, char *out_socket, size_t out_cap) {
    struct wl_display *display = wl_display_create();
    if (!display) return NULL;

    ts_server *s = (ts_server *)calloc(1, sizeof(*s));
    if (!s) {
        wl_display_destroy(display);
        return NULL;
    }
    s->display = display;
    s->loop = wl_display_get_event_loop(display);

    const char *sock = wl_display_add_socket_auto(display, socket_name && socket_name[0] ? socket_name : NULL);
    if (!sock) {
        ts_server_destroy(s);
        return NULL;
    }
    if (out_socket && out_cap > 0) {
        snprintf(out_socket, out_cap, "%s", sock);
    }

    if (wl_display_init_shm(display) != 0) {
        ts_server_destroy(s);
        return NULL;
    }

    s->g_compositor = wl_global_create(display, &wl_compositor_interface, TESSERA_COMPOSITOR_VERSION, s, compositor_bind);
    s->g_output = wl_global_create(display, &wl_output_interface, TESSERA_OUTPUT_VERSION, NULL, output_bind);
    if (!s->g_compositor || !s->g_output) {
        ts_server_destroy(s);
        return NULL;
    }
    add_signal_sources(s);
    return s;
}

void ts_server_set_hooks(ts_server *s, const ts_surface_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->hooks = *hooks;
    s->user = user;
}

static int handle_signal(int signal_number, void *data) {
    (void)signal_number;
    ts_server *s = (ts_server *)data;
    if (s) wl_display_terminate(s->display);
    return 0;
}

static void add_signal_sources(ts_server *s) {
    struct wl_event_source *src;
    src = wl_event_loop_add_signal(s->loop, SIGINT, handle_signal, s);
    if (src) wl_event_source_check(src);
    src = wl_event_loop_add_signal(s->loop, SIGTERM, handle_signal, s);
    if (src) wl_event_source_check(src);
}

int ts_server_get_fd(ts_server *s) {
    return s ? wl_event_loop_get_fd(s->loop) : -1;
}

void ts_server_run(ts_server *s) {
    if (!s) return;
    wl_display_run(s->display);
    wl_display_flush_clients(s->display);
}

void ts_server_stop(ts_server *s) {
    if (s) wl_display_terminate(s->display);
}

void ts_server_destroy(ts_server *s) {
    if (!s) return;
    /* wl_display_destroy runs resource destroy listeners, so globals are torn down safely. */
    wl_display_destroy(s->display);
    free(s);
}
