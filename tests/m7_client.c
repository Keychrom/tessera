/* M7 test client: cursor surface lifecycle, role error rejection, xdg_activation_v1. */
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
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"

static struct wl_display *g_dpy;
static struct wl_compositor *g_comp;
static struct wl_shm *g_shm;
static struct xdg_wm_base *g_wm_base;
static struct wl_seat *g_seat;
static struct wl_pointer *g_ptr;
static struct wl_keyboard *g_kb;
static struct xdg_activation_v1 *g_act;

static int g_main_mapped = 0;

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int pump_ms(int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms && wl_display_get_error(g_dpy) == 0) {
        while (wl_display_prepare_read(g_dpy) != 0) wl_display_dispatch_pending(g_dpy);
        wl_display_flush(g_dpy);
        int slice = timeout_ms - waited;
        if (slice > 50) slice = 50;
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

static struct wl_buffer *make_pattern_buf(uint32_t w, uint32_t h, uint32_t bg_argb, int cursor_marker) {
    size_t stride = w * 4u, size = stride * h;
    int fd = memfd_create("m7buf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c = bg_argb;
            if (cursor_marker && x >= 16 && x < 20 && y >= 8 && y < 12) {
                c = 0xff00ffffu; /* cyan marker exactly at hotspot (16, 8) */
            }
            p[y * w + x] = c;
        }
    }
    munmap(p, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int32_t)size);
    close(fd);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, (int32_t)w, (int32_t)h, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    return b;
}

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data; (void)ver;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        g_comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        g_shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, xdg_wm_base_interface.name)) {
        g_wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    } else if (!strcmp(iface, wl_seat_interface.name)) {
        g_seat = wl_registry_bind(r, name, &wl_seat_interface, 4);
    } else if (!strcmp(iface, xdg_activation_v1_interface.name)) {
        g_act = wl_registry_bind(r, name, &xdg_activation_v1_interface, 1);
    }
}
static void reg_global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_global_remove };

static void wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
    (void)d; (void)t; (void)w; (void)h; (void)s;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close };

/* ---------------- Mode 1: cursor client ---------------- */

static struct wl_surface *g_csurf;
static struct wl_surface *g_main_surf;
static uint32_t g_last_enter_serial = 0;
static long long g_t_cursor_set = 0;
static int g_cursor_set_done = 0, g_null_cursor_sent = 0;

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface,
                      wl_fixed_t sx, wl_fixed_t sy) {
    (void)data; (void)sx; (void)sy;
    g_last_enter_serial = serial;
    if (surface != g_main_surf || g_cursor_set_done) return;
    g_csurf = wl_compositor_create_surface(g_comp);
    struct wl_buffer *cb = make_pattern_buf(32, 32, 0xffff00ffu /* magenta */, 1);
    wl_surface_attach(g_csurf, cb, 0, 0);
    wl_surface_damage(g_csurf, 0, 0, 32, 32);
    wl_pointer_set_cursor(p, serial, g_csurf, 16, 8);
    wl_surface_commit(g_csurf);
    wl_display_flush(g_dpy);
    g_cursor_set_done = 1;
    g_t_cursor_set = now_ms();
    printf("M7_SET_CURSOR_OK hx=16 hy=8 serial=%u\n", serial);
    fflush(stdout);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)data; (void)p; (void)serial; (void)s;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d;(void)p;(void)t;(void)x;(void)y; }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d;(void)p;(void)s;(void)t;(void)b;(void)st; }
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d;(void)p;(void)t;(void)a;(void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }

static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_discrete = ptr_axis_discrete,
    .axis_stop = ptr_axis_stop,
};

static void cursor_xsurf_configure(void *data, struct xdg_surface *xsurf, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(xsurf, serial);
    if (!g_main_mapped) {
        struct wl_buffer *b = make_pattern_buf(400, 300, 0xff1c3250u, 0);
        wl_surface_attach(g_main_surf, b, 0, 0);
        wl_surface_damage(g_main_surf, 0, 0, 400, 300);
        wl_surface_commit(g_main_surf);
        wl_display_flush(g_dpy);
        g_main_mapped = 1;
        printf("M7_CURSOR_MAIN_MAPPED\n");
        fflush(stdout);
    }
}
static const struct xdg_surface_listener cursor_xsurf_listener = { cursor_xsurf_configure };

static int run_cursor(void) {
    g_main_surf = wl_compositor_create_surface(g_comp);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(g_wm_base, g_main_surf);
    xdg_surface_add_listener(xs, &cursor_xsurf_listener, NULL);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(top, &top_listener, NULL);
    xdg_toplevel_set_app_id(top, "m7-cursor");
    xdg_toplevel_set_title(top, "M7 Cursor Window");
    wl_surface_commit(g_main_surf);
    if (!g_ptr) g_ptr = wl_seat_get_pointer(g_seat);
    wl_pointer_add_listener(g_ptr, &ptr_listener, NULL);
    wl_display_flush(g_dpy);

    while (wl_display_get_error(g_dpy) == 0) {
        pump_ms(100);
        if (g_cursor_set_done && !g_null_cursor_sent && now_ms() - g_t_cursor_set > 5500) {
            wl_pointer_set_cursor(g_ptr, g_last_enter_serial, NULL, 0, 0);
            wl_display_flush(g_dpy);
            g_null_cursor_sent = 1;
            printf("M7_NULL_CURSOR_OK\n");
            fflush(stdout);
        }
    }
    return wl_display_get_error(g_dpy) ? 0 : 1;
}

/* ---------------- Mode 2: roleerr (set_cursor on an xdg_toplevel surface) ---------------- */

static struct wl_surface *g_role_surf;
static int g_role_mapped = 0, g_role_tried = 0;

static void role_xsurf_configure(void *data, struct xdg_surface *xsurf, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(xsurf, serial);
    if (!g_role_mapped) {
        struct wl_buffer *b = make_pattern_buf(320, 200, 0xff303030u, 0);
        wl_surface_attach(g_role_surf, b, 0, 0);
        wl_surface_damage(g_role_surf, 0, 0, 320, 200);
        wl_surface_commit(g_role_surf);
        wl_display_flush(g_dpy);
        g_role_mapped = 1;
    }
}
static const struct xdg_surface_listener role_xsurf_listener = { role_xsurf_configure };

static int run_roleerr(void) {
    g_role_surf = wl_compositor_create_surface(g_comp);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(g_wm_base, g_role_surf);
    xdg_surface_add_listener(xs, &role_xsurf_listener, NULL);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(top, &top_listener, NULL);
    wl_surface_commit(g_role_surf);
    if (!g_ptr) g_ptr = wl_seat_get_pointer(g_seat);
    wl_pointer_add_listener(g_ptr, &ptr_listener, NULL);
    wl_display_flush(g_dpy);

    for (int i = 0; i < 40 && !g_role_tried && wl_display_get_error(g_dpy) == 0; i++) {
        pump_ms(50);
        if (g_role_mapped) {
            /* Surface now has xdg_toplevel role; reusing it as a cursor must be a fatal error. */
            wl_pointer_set_cursor(g_ptr, 1, g_role_surf, 0, 0);
            wl_display_flush(g_dpy);
            g_role_tried = 1;
        }
    }
    pump_ms(1000);
    int err = wl_display_get_error(g_dpy);
    if (err != 0) {
        printf("M7_ROLEERR_REJECTED error=%d\n", err);
        fflush(stdout);
        return 0;
    }
    fprintf(stderr, "roleerr: expected protocol error for set_cursor on toplevel surface\n");
    return 8;
}

/* ---------------- Mode 3: act (xdg_activation_v1) ---------------- */

struct ActWin {
    struct wl_surface *surf;
    struct xdg_surface *xsurf;
    struct xdg_toplevel *top;
    int mapped;
    uint32_t color;
};

static struct ActWin g_aw[2];
static struct wl_surface *g_kb_focus_surf = NULL;
static int g_got_token = 0;
static char g_token[128];

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t sz) {
    (void)d; (void)k; (void)fmt; (void)sz;
    if (fd >= 0) close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf, struct wl_array *keys) {
    (void)d; (void)k; (void)s; (void)keys;
    g_kb_focus_surf = surf;
    printf("M7_KB_ENTER surf=%p\n", (void*)surf);
    fflush(stdout);
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf) {
    (void)d; (void)k; (void)s;
    if (g_kb_focus_surf == surf) g_kb_focus_surf = NULL;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t st) { (void)d;(void)k;(void)s;(void)t;(void)key;(void)st; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp) { (void)d;(void)k;(void)s;(void)dep;(void)lat;(void)lck;(void)grp; }
static void kb_rep(void *d, struct wl_keyboard *k, int32_t r, int32_t dly) { (void)d; (void)k; (void)r; (void)dly; }

static const struct wl_keyboard_listener kb_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = kb_mods,
    .repeat_info = kb_rep,
};

static void aw_configure(void *data, struct xdg_surface *xsurf, uint32_t serial) {
    struct ActWin *w = (struct ActWin *)data;
    xdg_surface_ack_configure(xsurf, serial);
    if (!w->mapped) {
        struct wl_buffer *b = make_pattern_buf(360, 260, w->color, 0);
        wl_surface_attach(w->surf, b, 0, 0);
        wl_surface_damage(w->surf, 0, 0, 360, 260);
        wl_surface_commit(w->surf);
        wl_display_flush(g_dpy);
        w->mapped = 1;
        printf("M7_ACT_WIN_MAPPED %p\n", (void*)w->surf);
        fflush(stdout);
    }
}
static const struct xdg_surface_listener aw_xsurf_listener = { aw_configure };

static void token_done_cb(void *data, struct xdg_activation_token_v1 *tok, const char *token) {
    (void)data; (void)tok;
    snprintf(g_token, sizeof(g_token), "%s", token ? token : "");
    g_got_token = 1;
    printf("M7_TOKEN_DONE len=%zu\n", strlen(g_token));
    fflush(stdout);
}
static const struct xdg_activation_token_v1_listener tok_listener = { token_done_cb };

static int run_act(void) {
    for (int i = 0; i < 2; i++) {
        g_aw[i].color = (i == 0) ? 0xff204020u : 0xff402040u;
        g_aw[i].surf = wl_compositor_create_surface(g_comp);
        g_aw[i].xsurf = xdg_wm_base_get_xdg_surface(g_wm_base, g_aw[i].surf);
        xdg_surface_add_listener(g_aw[i].xsurf, &aw_xsurf_listener, &g_aw[i]);
        g_aw[i].top = xdg_surface_get_toplevel(g_aw[i].xsurf);
        xdg_toplevel_add_listener(g_aw[i].top, &top_listener, NULL);
        xdg_toplevel_set_app_id(g_aw[i].top, i == 0 ? "m7-act-1" : "m7-act-2");
        wl_surface_commit(g_aw[i].surf);
    }
    if (!g_kb) {
        g_kb = wl_seat_get_keyboard(g_seat);
        wl_keyboard_add_listener(g_kb, &kb_listener, NULL);
    }
    wl_display_flush(g_dpy);

    for (int i = 0; i < 40 && !(g_aw[0].mapped && g_aw[1].mapped); i++) pump_ms(50);
    if (!(g_aw[0].mapped && g_aw[1].mapped)) {
        fprintf(stderr, "act: windows failed to map\n");
        return 10;
    }
    /* Ensure focus settles on first window (s1) before activating s2. */
    pump_ms(500);
    printf("M7_ACT_INITIAL kb=%p s1=%p s2=%p\n", (void*)g_kb_focus_surf, (void*)g_aw[0].surf, (void*)g_aw[1].surf);
    fflush(stdout);

    struct xdg_activation_token_v1 *tok = xdg_activation_v1_get_activation_token(g_act);
    xdg_activation_token_v1_add_listener(tok, &tok_listener, NULL);
    xdg_activation_token_v1_set_surface(tok, g_aw[0].surf);
    xdg_activation_token_v1_set_app_id(tok, "m7-act-test");
    xdg_activation_token_v1_commit(tok);
    for (int i = 0; i < 30 && !g_got_token; i++) pump_ms(50);
    if (!g_got_token || strlen(g_token) < 8) {
        fprintf(stderr, "act: token not received\n");
        return 11;
    }
    printf("M7_TOKEN_OK len=%zu\n", strlen(g_token));
    fflush(stdout);
    /* Spec: token stays valid even after destroying the token object. */
    xdg_activation_token_v1_destroy(tok);
    wl_display_flush(g_dpy);

    /* Activate s2 using the token. */
    xdg_activation_v1_activate(g_act, g_token, g_aw[1].surf);
    for (int i = 0; i < 30 && g_kb_focus_surf != g_aw[1].surf; i++) pump_ms(50);
    pump_ms(300);
    if (g_kb_focus_surf != g_aw[1].surf) {
        fprintf(stderr, "act: s2 did not receive keyboard focus (kb=%p s2=%p)\n", (void*)g_kb_focus_surf, (void*)g_aw[1].surf);
        return 12;
    }
    printf("M7_ACT_S2_FOCUSED\n");
    fflush(stdout);

    /* Reuse consumed token: must be ignored, focus stays on s2. */
    xdg_activation_v1_activate(g_act, g_token, g_aw[0].surf);
    pump_ms(600);
    if (g_kb_focus_surf != g_aw[1].surf) {
        fprintf(stderr, "act: consumed token was reused!\n");
        return 13;
    }
    printf("M7_ACT_REUSE_IGNORED\n");
    fflush(stdout);

    /* Unknown token: must be ignored. */
    xdg_activation_v1_activate(g_act, "unknown-bogus-token-0000000000000000", g_aw[0].surf);
    pump_ms(500);
    if (g_kb_focus_surf != g_aw[1].surf) {
        fprintf(stderr, "act: unknown token was accepted!\n");
        return 14;
    }
    printf("M7_ACT_UNKNOWN_IGNORED\n");
    fflush(stdout);

    while (wl_display_get_error(g_dpy) == 0) pump_ms(200);
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGALRM, SIG_DFL);
    alarm(25);
    const char *mode = argc > 1 ? argv[1] : "cursor";

    g_dpy = wl_display_connect(NULL);
    if (!g_dpy) { fprintf(stderr, "cannot connect WAYLAND_DISPLAY\n"); return 2; }
    struct wl_registry *reg = wl_display_get_registry(g_dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(g_dpy);
    xdg_wm_base_add_listener(g_wm_base, &wm_base_listener, NULL);
    if (g_seat && strcmp(mode, "act") != 0) {
        g_ptr = wl_seat_get_pointer(g_seat);
    }
    wl_display_roundtrip(g_dpy);

    if (!g_comp || !g_shm || !g_wm_base || !g_seat) {
        fprintf(stderr, "missing core globals\n");
        return 3;
    }

    if (!strcmp(mode, "cursor")) return run_cursor();
    if (!strcmp(mode, "roleerr")) return run_roleerr();
    if (!strcmp(mode, "act")) {
        if (!g_act) { fprintf(stderr, "xdg_activation_v1 global missing\n"); return 4; }
        return run_act();
    }
    fprintf(stderr, "unknown mode: %s\n", mode);
    return 5;
}
