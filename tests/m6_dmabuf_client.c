#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"

#define DRM_FORMAT_ARGB8888 0x34325241u
#define DRM_FORMAT_XRGB8888 0x34325258u
#define TEST_W 360
#define TEST_H 240

static struct wl_display *g_dpy;
static struct wl_compositor *g_comp;
static struct xdg_wm_base *g_wm_base;
static struct zwp_linux_dmabuf_v1 *g_dmabuf;
static struct wl_surface *g_surf;
static struct xdg_surface *g_xsurf;
static struct xdg_toplevel *g_top;
static struct wl_buffer *g_buf;

static int g_fmt_count = 0;
static int g_mod_count = 0;
static int g_saw_argb = 0, g_saw_xrgb = 0, g_saw_linear_mod = 0;
static int g_created_event_ok = 0;
static int g_failed_event_ok = 0;
static int g_configured = 0;
static int g_committed = 0;
static int g_mode_is_immed = 0;

static void on_alarm(int sig) {
    (void)sig;
    _exit(3); /* timeout marker */
}

static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        g_comp = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        g_wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
    } else if (strcmp(iface, zwp_linux_dmabuf_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        g_dmabuf = wl_registry_bind(reg, name, &zwp_linux_dmabuf_v1_interface, v);
    }
}

static void registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener reg_listener = { registry_global, registry_remove };

static void dmabuf_format_cb(void *data, struct zwp_linux_dmabuf_v1 *z, uint32_t fmt) {
    (void)data; (void)z;
    g_fmt_count++;
    if (fmt == DRM_FORMAT_ARGB8888) g_saw_argb = 1;
    if (fmt == DRM_FORMAT_XRGB8888) g_saw_xrgb = 1;
}

static void dmabuf_modifier_cb(void *data, struct zwp_linux_dmabuf_v1 *z, uint32_t fmt,
                               uint32_t hi, uint32_t lo) {
    (void)data; (void)z; (void)fmt;
    g_mod_count++;
    if (hi == 0 && lo == 0) g_saw_linear_mod = 1;
}

static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = {
    dmabuf_format_cb, dmabuf_modifier_cb
};

static void buf_created_cb(void *data, struct zwp_linux_buffer_params_v1 *params, struct wl_buffer *buf) {
    (void)data;
    g_buf = buf;
    g_created_event_ok = 1;
    (void)params;
}

static void buf_failed_cb(void *data, struct zwp_linux_buffer_params_v1 *params) {
    (void)data; (void)params;
    g_failed_event_ok = 1;
}

static const struct zwp_linux_buffer_params_v1_listener params_listener = {
    buf_created_cb, buf_failed_cb
};

static void wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void xsurf_configure(void *data, struct xdg_surface *xsurf, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(xsurf, serial);
    g_configured = 1;
    if (g_buf && !g_committed) {
        wl_surface_attach(g_surf, g_buf, 0, 0);
        wl_surface_damage(g_surf, 0, 0, TEST_W, TEST_H);
        wl_surface_commit(g_surf);
        wl_display_flush(g_dpy);
        g_committed = 1;
        printf("M6_COMMITTED_OK\n");
        fflush(stdout);
    }
}
static const struct xdg_surface_listener xsurf_listener = { xsurf_configure };

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
    (void)d; (void)t; (void)w; (void)h; (void)s;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close };

static int alloc_test_memfd(int *out_fd, int y_invert) {
    int fd = memfd_create("tessera-m6-dmabuf", MFD_CLOEXEC);
    if (fd < 0) return -1;
    size_t stride = (size_t)TEST_W * 4u;
    size_t total = stride * TEST_H;
    if (ftruncate(fd, (off_t)total) != 0) { close(fd); return -2; }
    uint32_t *pix = (uint32_t *)mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pix == MAP_FAILED) { close(fd); return -3; }
    for (int y = 0; y < TEST_H; y++) {
        int ty = y_invert ? (TEST_H - 1 - y) : y;
        for (int x = 0; x < TEST_W; x++) {
            uint32_t c = (x < TEST_W / 2) ? 0xffff0000u : 0xff0000ffu; /* left red, right blue (0xAARRGGBB) */
            if (ty >= 8 && ty < 18) c = 0xffffffffu; /* white top bar */
            if (x >= 20 && x < 50 && ty >= 40 && ty < 70) c = 0xff00ff00u; /* green square top-left */
            pix[y * TEST_W + x] = c;
        }
    }
    munmap(pix, total);
    *out_fd = fd;
    return 0;
}


static int pump_events_timeout_ms(int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms && wl_display_get_error(g_dpy) == 0) {
        while (wl_display_prepare_read(g_dpy) != 0) wl_display_dispatch_pending(g_dpy);
        wl_display_flush(g_dpy);
        int slice = timeout_ms - waited;
        if (slice > 100) slice = 100;
        struct pollfd pfd = { wl_display_get_fd(g_dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, slice);
        waited += slice;
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_read_events(g_dpy) < 0) break;
        } else {
            wl_display_cancel_read(g_dpy);
        }
        wl_display_dispatch_pending(g_dpy);
    }
    return wl_display_get_error(g_dpy);
}

int main(int argc, char **argv) {
    signal(SIGALRM, on_alarm);
    alarm(15);
    const char *mode = argc > 1 ? argv[1] : "event";
    g_mode_is_immed = (strcmp(mode, "immed") == 0);
    int y_invert = (argc > 2 && strcmp(argv[2], "yinv") == 0) ? 1 : 0;

    g_dpy = wl_display_connect(NULL);
    if (!g_dpy) { fprintf(stderr, "cannot connect WAYLAND_DISPLAY\n"); return 2; }
    struct wl_registry *reg = wl_display_get_registry(g_dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(g_dpy);

    if (!g_comp || !g_wm_base || !g_dmabuf) {
        fprintf(stderr, "missing globals comp=%p wm=%p dmabuf=%p\n", (void*)g_comp, (void*)g_wm_base, (void*)g_dmabuf);
        return 3;
    }
    zwp_linux_dmabuf_v1_add_listener(g_dmabuf, &dmabuf_listener, NULL);
    xdg_wm_base_add_listener(g_wm_base, &wm_base_listener, NULL);
    wl_display_roundtrip(g_dpy);

    int formats_ok = g_fmt_count >= 2 && g_saw_argb && g_saw_xrgb;
    int linear_mod_ok = g_mod_count >= 2 && g_saw_linear_mod;
    printf("M6_FORMATS fmt_count=%d mod_count=%d formats_ok=%d linear_mod_ok=%d ver=%u\n",
           g_fmt_count, g_mod_count, formats_ok, linear_mod_ok, zwp_linux_dmabuf_v1_get_version(g_dmabuf));
    fflush(stdout);

    int fd = -1;
    if (alloc_test_memfd(&fd, y_invert) != 0) { fprintf(stderr, "memfd failed\n"); return 4; }
    size_t stride = (size_t)TEST_W * 4u;

    struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(g_dmabuf);
    zwp_linux_buffer_params_v1_add_listener(params, &params_listener, NULL);

    if (strcmp(mode, "failmod") == 0) {
        /* Non-advertised non-linear modifier: expect non-fatal 'failed' event. */
        zwp_linux_buffer_params_v1_add(params, fd, 0, 0, (uint32_t)stride, 0, 1u);
        zwp_linux_buffer_params_v1_create(params, TEST_W, TEST_H, DRM_FORMAT_ARGB8888, 0);
        wl_display_flush(g_dpy);
        for (int i = 0; i < 20 && !g_failed_event_ok && wl_display_get_error(g_dpy) == 0; i++) {
            pump_events_timeout_ms(100);
        }
        if (g_failed_event_ok && wl_display_get_error(g_dpy) == 0) {
            printf("M6_FAILED_EVENT_OK non_fatal=1\n");
            return 0;
        }
        fprintf(stderr, "expected non-fatal failed event (failed=%d err=%d)\n", g_failed_event_ok, wl_display_get_error(g_dpy));
        return 5;
    }

    if (strcmp(mode, "badfmt") == 0) {
        /* Invalid DRM fourcc: expect fatal INVALID_FORMAT protocol error. */
        zwp_linux_buffer_params_v1_add(params, fd, 0, 0, (uint32_t)stride, 0, 0);
        zwp_linux_buffer_params_v1_create(params, TEST_W, TEST_H, 0x12345678u, 0);
        wl_display_flush(g_dpy);
        pump_events_timeout_ms(1500);
        int err = wl_display_get_error(g_dpy);
        printf("M6_BADFMT err=%d\n", err);
        fflush(stdout);
        if (err != 0) {
            printf("M6_BADFMT_REJECTED error=%d\n", err);
            return 0;
        }
        return 6;
    }

    uint32_t flags = y_invert ? 1u : 0u;
    uint32_t fmt = y_invert ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_ARGB8888;
    zwp_linux_buffer_params_v1_add(params, fd, 0, 0, (uint32_t)stride, 0, 0);
    if (g_mode_is_immed) {
        g_buf = zwp_linux_buffer_params_v1_create_immed(params, TEST_W, TEST_H, fmt, flags);
        printf("M6_CREATED_IMMED ptr=%p\n", (void*)g_buf);
    } else {
        zwp_linux_buffer_params_v1_create(params, TEST_W, TEST_H, fmt, flags);
        wl_display_flush(g_dpy);
        pump_events_timeout_ms(1500);
        printf("M6_CREATED_EVENT ok=%d ptr=%p\n", g_created_event_ok, (void*)g_buf);
    }
    fflush(stdout);
    if (!g_buf) {
        fprintf(stderr, "wl_buffer creation failed\n");
        return 7;
    }

    g_surf = wl_compositor_create_surface(g_comp);
    g_xsurf = xdg_wm_base_get_xdg_surface(g_wm_base, g_surf);
    xdg_surface_add_listener(g_xsurf, &xsurf_listener, NULL);
    g_top = xdg_surface_get_toplevel(g_xsurf);
    xdg_toplevel_add_listener(g_top, &top_listener, NULL);
    xdg_toplevel_set_app_id(g_top, mode);
    xdg_toplevel_set_title(g_top, g_mode_is_immed ? "M6 dmabuf immed" : "M6 dmabuf event");
    wl_surface_commit(g_surf);
    wl_display_flush(g_dpy);

    pump_events_timeout_ms(800);
    for (int i = 0; i < 120 && wl_display_get_error(g_dpy) == 0; i++) {
        while (wl_display_prepare_read(g_dpy) != 0) wl_display_dispatch_pending(g_dpy);
        wl_display_flush(g_dpy);
        struct pollfd pfd = { wl_display_get_fd(g_dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, 100);
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_read_events(g_dpy) < 0) break;
        } else {
            wl_display_cancel_read(g_dpy);
        }
        wl_display_dispatch_pending(g_dpy);
    }
    printf("M6_DONE configured=%d committed=%d\n", g_configured, g_committed);
    return g_committed ? 0 : 8;
}
