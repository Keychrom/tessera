/*
 * popup_client.c - Minimal Wayland xdg-shell test client that maps a solid-green
 * toplevel and a solid-magenta xdg_popup anchored relative to it.
 *
 * Used to verify popup positioning, stacking (drawn above tiling toplevels),
 * reposition handling, and popup_done dismissal in tessera's self-test.
 *
 * Exit codes:
 *   0 = clean dismissal via xdg_popup.popup_done
 *   2 = timeout before popup_done
 *   1 = Wayland / protocol setup error
 */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

struct app_state {
    struct wl_display *dpy;
    struct wl_compositor *comp;
    struct xdg_wm_base *wm_base;

    struct wl_surface *top_surf;
    struct xdg_surface *top_xdg;
    struct xdg_toplevel *top;

    struct wl_surface *pop_surf;
    struct xdg_surface *pop_xdg;
    struct xdg_popup *pop;

    int top_configured;
    int pop_configured;
    int got_popup_done;
};

static struct wl_shm *g_shm = NULL;

static void fill_shm_buffer(struct wl_surface *surf, int w, int h,
                            uint8_t r, uint8_t g, uint8_t b) {
    const size_t stride = (size_t)w * 4;
    const size_t size = stride * (size_t)h;
    char name[] = "/tmp/tessera-popup-shm-XXXXXX";
    int fd = mkstemp(name);
    if (fd < 0) {
        fprintf(stderr, "popup_client: mkstemp failed: %s\n", strerror(errno));
        exit(1);
    }
    unlink(name);
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        exit(1);
    }
    uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        exit(1);
    }
    uint32_t px = (uint32_t)0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (int i = 0; i < w * h; i++) data[i] = px;
    munmap(data, size);

    struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int32_t)size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, (int32_t)stride,
                                                      WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surf, buf, 0, 0);
    wl_surface_damage(surf, 0, 0, w, h);
    wl_surface_commit(surf);
}

struct globals { struct wl_compositor *comp; struct xdg_wm_base *wm; struct wl_shm *shm; };
static void on_global(void *data, struct wl_registry *reg, uint32_t name,
                      const char *iface, uint32_t ver) {
    struct globals *g = data;
    (void)ver;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        g->comp = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        g->wm = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        g->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    }
}
static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}
static const struct wl_registry_listener globals_listener = {
    on_global, on_global_remove
};

static void wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct app_state *st = data;
    xdg_surface_ack_configure(xs, serial);
    if (xs == st->top_xdg) st->top_configured++;
    if (xs == st->pop_xdg) st->pop_configured++;
}
static const struct xdg_surface_listener xdg_surface_listener_impl = { xdg_surface_configure };

static void toplevel_configure(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h,
                               struct wl_array *states) {
    (void)data; (void)tl; (void)w; (void)h; (void)states;
}
static void toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)data; (void)tl;
}
static const struct xdg_toplevel_listener toplevel_listener_impl = {
    toplevel_configure, toplevel_close
};

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y,
                            int32_t width, int32_t height) {
    (void)data; (void)p;
    printf("POPUP_CONFIGURE %d %d %d %d\n", x, y, width, height);
    fflush(stdout);
}
static void popup_done(void *data, struct xdg_popup *p) {
    struct app_state *st = data;
    st->got_popup_done = 1;
    printf("POPUP_DONE\n");
    fflush(stdout);
    (void)p;
}
static void popup_repositioned(void *data, struct xdg_popup *p, uint32_t token) {
    (void)data; (void)p; (void)token;
}
static const struct xdg_popup_listener popup_listener_impl = {
    popup_configure, popup_done, popup_repositioned
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

int main(int argc, char **argv) {
    int timeout_ms = 15000;
    const char *env_ms = getenv("POPUP_TIMEOUT_MS");
    if (env_ms) timeout_ms = atoi(env_ms);

    struct app_state st;
    memset(&st, 0, sizeof(st));

    st.dpy = wl_display_connect(NULL);
    if (!st.dpy) {
        fprintf(stderr, "popup_client: wl_display_connect failed\n");
        return 1;
    }

    struct globals g = {0};
    struct wl_registry *reg = wl_display_get_registry(st.dpy);
    wl_registry_add_listener(reg, &globals_listener, &g);
    if (wl_display_roundtrip(st.dpy) < 0 || !g.comp || !g.wm || !g.shm) {
        fprintf(stderr, "popup_client: missing required globals\n");
        return 1;
    }
    g_shm = g.shm;
    xdg_wm_base_add_listener(g.wm, &wm_base_listener, NULL);

    /* Parent toplevel */
    st.top_surf = wl_compositor_create_surface(g.comp);
    st.top_xdg = xdg_wm_base_get_xdg_surface(g.wm, st.top_surf);
    xdg_surface_add_listener(st.top_xdg, &xdg_surface_listener_impl, &st);
    st.top = xdg_surface_get_toplevel(st.top_xdg);
    xdg_toplevel_add_listener(st.top, &toplevel_listener_impl, &st);
    xdg_toplevel_set_title(st.top, "tessera-popup-test-parent");
    xdg_toplevel_set_app_id(st.top, "tessera-popup-test");
    wl_surface_commit(st.top_surf);
    if (wl_display_roundtrip(st.dpy) < 0) return 1;

    for (int i = 0; i < 50 && !st.top_configured; i++) {
        if (wl_display_dispatch(st.dpy) < 0) return 1;
    }
    fill_shm_buffer(st.top_surf, 300, 200, 0, 180, 60);

    /* Child popup anchored 20,20 inside parent, anchored top-left -> grows bottom-right */
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(g.wm);
    xdg_positioner_set_size(pos, 160, 100);
    xdg_positioner_set_anchor_rect(pos, 20, 20, 1, 1);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_offset(pos, 0, 0);

    st.pop_surf = wl_compositor_create_surface(g.comp);
    st.pop_xdg = xdg_wm_base_get_xdg_surface(g.wm, st.pop_surf);
    xdg_surface_add_listener(st.pop_xdg, &xdg_surface_listener_impl, &st);
    st.pop = xdg_surface_get_popup(st.pop_xdg, st.top_xdg, pos);
    xdg_popup_add_listener(st.pop, &popup_listener_impl, &st);
    xdg_positioner_destroy(pos);
    wl_surface_commit(st.pop_surf);
    if (wl_display_roundtrip(st.dpy) < 0) return 1;

    for (int i = 0; i < 50 && !st.pop_configured; i++) {
        if (wl_display_dispatch(st.dpy) < 0) return 1;
    }
    fill_shm_buffer(st.pop_surf, 160, 100, 210, 0, 210);

    printf("POPUP_READY\n");
    fflush(stdout);

    long long start = now_ms();
    int exit_code = 2;
    while (now_ms() - start < timeout_ms && !st.got_popup_done) {
        struct pollfd pfd = { .fd = wl_display_get_fd(st.dpy), .events = POLLIN, .revents = 0 };
        int timeout = timeout_ms - (int)(now_ms() - start);
        if (timeout > 100) timeout = 100;
        wl_display_flush(st.dpy);
        int pr = poll(&pfd, 1, timeout);
        if (pr < 0 && errno == EINTR) continue;
        if (pr > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_dispatch(st.dpy) < 0) {
                exit_code = 1;
                break;
            }
        } else {
            wl_display_dispatch_pending(st.dpy);
        }
    }
    if (st.got_popup_done) exit_code = 0;

    if (st.pop) xdg_popup_destroy(st.pop);
    if (st.pop_xdg) xdg_surface_destroy(st.pop_xdg);
    if (st.pop_surf) wl_surface_destroy(st.pop_surf);
    if (st.top) xdg_toplevel_destroy(st.top);
    if (st.top_xdg) xdg_surface_destroy(st.top_xdg);
    if (st.top_surf) wl_surface_destroy(st.top_surf);
    wl_display_flush(st.dpy);
    wl_display_disconnect(st.dpy);
    printf("POPUP_CLIENT_EXIT %d\n", exit_code);
    fflush(stdout);
    return exit_code;
}
