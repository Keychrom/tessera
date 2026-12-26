/* M10 integration test client.
 *
 * Modes (argv[1]):
 *   vp          wp_viewporter crop + destination scaling, UV crop pixel check, and
 *               viewport-only commit WITHOUT wl_surface.attach (retains buffer & updates size).
 *               Driven by /tmp/m10_vp_step values 1, 2, 3.
 *   vp-dup      duplicate wp_viewporter.get_viewport -> wp_viewporter.viewport_exists (0)
 *   vp-badval   wp_viewport.set_destination(0, 50) -> wp_viewport.bad_value (0)
 *   vp-badsize  fractional set_source width without destination -> wp_viewport.bad_size (1)
 *   vp-oob      set_source outside buffer bounds on commit -> wp_viewport.out_of_buffer (2)
 *   vp-nosurf   request on wp_viewport after wl_surface.destroy -> wp_viewport.no_surface (3)
 *   frac        wp_fractional_scale_v1 preferred_scale updates: expects initial 120 plus 180 and 150
 *   pres        wp_presentation feedback refresh_ns == 8333333 after compositor sets 120 Hz
 *   win         xdg_toplevel.set_minimized (step 1), Alt+X/F compositor bounds states (step 2),
 *               xdg_toplevel.resize request (step 3), stays alive until killed/closed.
 */
#define _GNU_SOURCE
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
#include "presentation-time-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

static struct wl_display *g_dpy;
static struct wl_compositor *g_comp;
static struct wl_shm *g_shm;
static struct xdg_wm_base *g_wm_base;
static struct wl_output *g_out;
static struct wl_seat *g_seat;
static struct wp_viewporter *g_vp_mgr;
static struct wp_fractional_scale_manager_v1 *g_frac_mgr;
static struct wp_presentation *g_pres;

static int g_dead = 0;

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void flush_now(void) {
    if (wl_display_flush(g_dpy) < 0) g_dead = 1;
}

static int pump_ms(int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms && !g_dead) {
        if (wl_display_get_error(g_dpy) != 0) { g_dead = 1; break; }
        if (wl_display_prepare_read(g_dpy) != 0) {
            if (wl_display_get_error(g_dpy) != 0) g_dead = 1;
            break;
        }
        flush_now();
        int slice = timeout_ms - waited;
        if (slice > 25) slice = 25;
        struct pollfd pfd = { wl_display_get_fd(g_dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, slice);
        waited += slice;
        if (pr < 0) {
            if (errno == EINTR) { wl_display_cancel_read(g_dpy); continue; }
            wl_display_cancel_read(g_dpy);
            g_dead = 1;
            break;
        }
        if (pr > 0) {
            if (pfd.revents & POLLNVAL) {
                wl_display_cancel_read(g_dpy);
                g_dead = 1;
                break;
            }
            if (pfd.revents & (POLLIN | POLLERR | POLLHUP)) {
                if (wl_display_read_events(g_dpy) < 0) { g_dead = 1; break; }
            } else {
                wl_display_cancel_read(g_dpy);
            }
        } else {
            wl_display_cancel_read(g_dpy);
        }
        wl_display_dispatch_pending(g_dpy);
        if (wl_display_get_error(g_dpy) != 0) { g_dead = 1; break; }
    }
    return g_dead;
}

static int display_failed(void) {
    if (g_dead || wl_display_get_error(g_dpy) != 0) return 1;
    const struct wl_interface *iface = NULL;
    wl_display_get_protocol_error(g_dpy, &iface, NULL);
    return iface != NULL;
}

static int read_step_file(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    int v = -1;
    if (fscanf(fp, "%d", &v) != 1) v = -1;
    fclose(fp);
    return v;
}

static int wait_step(const char *path, int want, int timeout_ms) {
    long long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms && !display_failed()) {
        if (read_step_file(path) >= want) return 1;
        pump_ms(40);
    }
    return read_step_file(path) >= want;
}

static struct wl_buffer *make_buf(uint32_t w, uint32_t h, uint32_t color) {
    size_t stride = (size_t)w * 4u, size = stride * h;
    int fd = memfd_create("m10buf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) p[y * w + x] = color;
    }
    munmap(p, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int)size);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, (int)w, (int)h, (int)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

static struct wl_buffer *make_quadrant_buf(void) {
    const uint32_t w = 200, h = 200;
    size_t stride = (size_t)w * 4u, size = stride * h;
    int fd = memfd_create("m10qbuf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c;
            if (x < 100 && y < 100) c = 0xffd81e1eu;        /* TL red */
            else if (x >= 100 && y < 100) c = 0xff1eb828u;  /* TR green */
            else if (x < 100 && y >= 100) c = 0xff1e32d8u;  /* BL blue */
            else c = 0xffe6c818u;                            /* BR yellow */
            p[y * w + x] = c;
        }
    }
    munmap(p, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int)size);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, 200, 200, (int)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

/* ---------------- Registry & xdg ---------------- */

static uint32_t g_last_output_scale = 1;
static int32_t g_last_mode_w = 0, g_last_mode_h = 0, g_last_refresh = 0;

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                         int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d;(void)o;(void)x;(void)y;(void)pw;(void)ph;(void)sub;(void)mk;(void)md;(void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)d; (void)o;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        g_last_mode_w = w; g_last_mode_h = h; g_last_refresh = refresh;
    }
}
static void out_done(void *d, struct wl_output *o) {
    (void)d; (void)o;
    printf("M10_OUTPUT_STATE scale=%u mode=%dx%d refresh=%d\n", g_last_output_scale, g_last_mode_w, g_last_mode_h, g_last_refresh);
    fflush(stdout);
}
static void out_scale(void *d, struct wl_output *o, int32_t factor) {
    (void)d; (void)o;
    g_last_output_scale = (uint32_t)factor;
}
static const struct wl_output_listener out_listener = { out_geometry, out_mode, out_done, out_scale };

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        g_comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        g_shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, xdg_wm_base_interface.name)) {
        g_wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    } else if (!strcmp(iface, wl_output_interface.name)) {
        if (!g_out) {
            uint32_t v = ver > 2 ? 2 : ver;
            g_out = wl_registry_bind(r, name, &wl_output_interface, v);
            wl_output_add_listener(g_out, &out_listener, NULL);
        }
    } else if (!strcmp(iface, wl_seat_interface.name)) {
        if (!g_seat) g_seat = wl_registry_bind(r, name, &wl_seat_interface, ver > 1 ? 1 : ver);
    } else if (!strcmp(iface, wp_viewporter_interface.name)) {
        g_vp_mgr = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    } else if (!strcmp(iface, wp_fractional_scale_manager_v1_interface.name)) {
        g_frac_mgr = wl_registry_bind(r, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (!strcmp(iface, wp_presentation_interface.name)) {
        g_pres = wl_registry_bind(r, name, &wp_presentation_interface, ver > 2 ? 2 : ver);
    }
}
static void reg_global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_global_remove };

static void wm_base_ping(void *d, struct xdg_wm_base *wb, uint32_t serial) {
    (void)d;
    xdg_wm_base_pong(wb, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static struct wl_surface *g_surf;
static struct xdg_surface *g_xs;
static struct xdg_toplevel *g_tl;
static int g_cfg_w = 0, g_cfg_h = 0;
static int g_cfg_tiled = 0, g_cfg_max = 0, g_cfg_full = 0, g_cfg_act = 0;
static int g_xs_cfg_count = 0;
static int g_auto_cfg = 0;
static int g_need_cfg_commit = 0;
static uint32_t g_win_color = 0xff3a78c8u;
static int g_close_req = 0;
static int g_saw_max = 0, g_saw_full = 0, g_saw_unbound = 0;
static int g_prev_bounded = 0;

static void commit_color_now(uint32_t w, uint32_t h, uint32_t color) {
    struct wl_buffer *b = make_buf(w, h, color);
    if (!b) return;
    wl_surface_attach(g_surf, b, 0, 0);
    wl_surface_damage(g_surf, 0, 0, (int32_t)w, (int32_t)h);
    wl_surface_commit(g_surf);
    flush_now();
}

static void tl_configure(void *d, struct xdg_toplevel *tl, int32_t w, int32_t h, struct wl_array *states) {
    (void)d; (void)tl;
    g_cfg_w = w; g_cfg_h = h;
    g_cfg_tiled = g_cfg_max = g_cfg_full = g_cfg_act = 0;
    uint32_t *st;
    wl_array_for_each(st, states) {
        if (*st == XDG_TOPLEVEL_STATE_MAXIMIZED) g_cfg_max = 1;
        else if (*st == XDG_TOPLEVEL_STATE_FULLSCREEN) g_cfg_full = 1;
        else if (*st == XDG_TOPLEVEL_STATE_ACTIVATED) g_cfg_act = 1;
        else if (*st == XDG_TOPLEVEL_STATE_TILED_LEFT || *st == XDG_TOPLEVEL_STATE_TILED_RIGHT ||
                 *st == XDG_TOPLEVEL_STATE_TILED_TOP || *st == XDG_TOPLEVEL_STATE_TILED_BOTTOM) g_cfg_tiled = 1;
    }
    if (g_auto_cfg) {
        if (g_cfg_full && !g_saw_full) {
            g_saw_full = 1;
            printf("M10_CFG_FULL %dx%d\n", g_cfg_w, g_cfg_h);
            fflush(stdout);
        } else if (g_cfg_max && !g_saw_max) {
            g_saw_max = 1;
            printf("M10_CFG_MAX %dx%d\n", g_cfg_w, g_cfg_h);
            fflush(stdout);
        } else if (!g_cfg_full && !g_cfg_max && (g_prev_bounded || g_saw_full || g_saw_max) && !g_saw_unbound) {
            g_saw_unbound = 1;
            printf("M10_CFG_UNBOUND %dx%d\n", g_cfg_w, g_cfg_h);
            fflush(stdout);
        }
        g_prev_bounded = (g_cfg_full || g_cfg_max) ? 1 : 0;
    }
}
static void tl_close(void *d, struct xdg_toplevel *tl) { (void)d; (void)tl; g_close_req = 1; }
static void tl_configure_bounds(void *d, struct xdg_toplevel *tl, int32_t w, int32_t h) { (void)d;(void)tl;(void)w;(void)h; }
static void tl_wm_capabilities(void *d, struct xdg_toplevel *tl, struct wl_array *caps) { (void)d;(void)tl;(void)caps; }
static const struct xdg_toplevel_listener tl_listener = {
    tl_configure, tl_close, tl_configure_bounds, tl_wm_capabilities,
};

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(xs, serial);
    g_xs_cfg_count++;
    if (g_auto_cfg && g_cfg_w > 0 && g_cfg_h > 0) {
        g_need_cfg_commit = 1;
    }
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static int map_toplevel(const char *title, uint32_t init_w, uint32_t init_h, uint32_t color) {
    g_win_color = color;
    g_surf = wl_compositor_create_surface(g_comp);
    g_xs = xdg_wm_base_get_xdg_surface(g_wm_base, g_surf);
    xdg_surface_add_listener(g_xs, &xs_listener, NULL);
    g_tl = xdg_surface_get_toplevel(g_xs);
    xdg_toplevel_add_listener(g_tl, &tl_listener, NULL);
    xdg_toplevel_set_title(g_tl, title);
    xdg_toplevel_set_app_id(g_tl, "tessera-m10");
    wl_surface_commit(g_surf);
    flush_now();

    long long t0 = now_ms();
    while (g_xs_cfg_count == 0 && now_ms() - t0 < 3000 && !display_failed()) pump_ms(50);
    if (g_xs_cfg_count == 0) return -1;

    uint32_t bw = g_cfg_w > 0 ? (uint32_t)g_cfg_w : init_w;
    uint32_t bh = g_cfg_h > 0 ? (uint32_t)g_cfg_h : init_h;
    g_auto_cfg = 1;
    commit_color_now(bw, bh, color);
    pump_ms(200);
    return display_failed() ? -1 : 0;
}

static int client_init(void) {
    g_dpy = wl_display_connect(NULL);
    if (!g_dpy) { fprintf(stderr, "wl_display_connect failed\n"); return -1; }
    struct wl_registry *reg = wl_display_get_registry(g_dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(g_dpy);
    if (!g_comp || !g_shm || !g_wm_base) {
        fprintf(stderr, "missing core globals\n");
        return -1;
    }
    xdg_wm_base_add_listener(g_wm_base, &wm_base_listener, NULL);
    wl_display_roundtrip(g_dpy);
    return 0;
}

/* ---------------- wp_viewporter modes ---------------- */

static int check_err_and_report(const char *expect_iface, int expect_code, const char *tag) {
    flush_now();
    for (int i = 0; i < 80 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        int code = wl_display_get_protocol_error(g_dpy, &iface, NULL);
        const char *iname = iface ? iface->name : "unknown";
        printf("%s code=%d iface=%s\n", tag, code, iname);
        fflush(stdout);
        if (code == expect_code && iface && strcmp(iname, expect_iface) == 0) return 0;
        return 4;
    }
    fprintf(stderr, "expected protocol error %s on %s did not occur\n", tag, expect_iface);
    return 5;
}

static int run_vp_dup(void) {
    if (!g_vp_mgr || map_toplevel("m10-vpdup", 300, 200, 0xff444444u) != 0) return 2;
    struct wp_viewport *v1 = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    struct wp_viewport *v2 = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    (void)v1; (void)v2;
    return check_err_and_report("wp_viewporter", WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS, "M10_VP_DUP_ERR");
}

static int run_vp_badval(void) {
    if (!g_vp_mgr || map_toplevel("m10-vpbadval", 300, 200, 0xff444444u) != 0) return 2;
    struct wp_viewport *v = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    wp_viewport_set_destination(v, 0, 50);
    return check_err_and_report("wp_viewport", WP_VIEWPORT_ERROR_BAD_VALUE, "M10_VP_BADVAL_ERR");
}

static int run_vp_badsize(void) {
    if (!g_vp_mgr || map_toplevel("m10-vpbadsize", 300, 200, 0xff444444u) != 0) return 2;
    struct wp_viewport *v = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    /* Fractional source width 50.5 (24.8 fixed-point) without set_destination is invalid on commit. */
    wp_viewport_set_source(v, wl_fixed_from_int(10), wl_fixed_from_int(10), wl_fixed_from_double(50.5), wl_fixed_from_int(80));
    wl_surface_commit(g_surf);
    return check_err_and_report("wp_viewport", WP_VIEWPORT_ERROR_BAD_SIZE, "M10_VP_BADSIZE_ERR");
}

static int run_vp_oob(void) {
    if (!g_vp_mgr || map_toplevel("m10-vpoob", 200, 100, 0xff444444u) != 0) return 2;
    struct wp_viewport *v = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    /* Source (150,0,100x100) exceeds logical surface width 200 (150+100=250 > 200). */
    wp_viewport_set_source(v, wl_fixed_from_int(150), wl_fixed_from_int(0), wl_fixed_from_int(100), wl_fixed_from_int(100));
    struct wl_buffer *b = make_buf(200, 100, 0xff22aa44u);
    wl_surface_attach(g_surf, b, 0, 0);
    wl_surface_commit(g_surf);
    return check_err_and_report("wp_viewport", WP_VIEWPORT_ERROR_OUT_OF_BUFFER, "M10_VP_OOB_ERR");
}

static int run_vp_nosurf(void) {
    if (!g_vp_mgr) return 2;
    struct wl_surface *s = wl_compositor_create_surface(g_comp);
    struct wp_viewport *v = wp_viewporter_get_viewport(g_vp_mgr, s);
    wl_surface_commit(s);
    wl_display_roundtrip(g_dpy);
    wl_surface_destroy(s);
    wl_display_roundtrip(g_dpy);
    wp_viewport_set_destination(v, 60, 60);
    return check_err_and_report("wp_viewport", WP_VIEWPORT_ERROR_NO_SURFACE, "M10_VP_NOSURF_ERR");
}

static int run_vp(void) {
    if (!g_vp_mgr) { fprintf(stderr, "no wp_viewporter global\n"); return 2; }
    remove("/tmp/m10_vp_step");
    if (map_toplevel("m10-vp", 400, 300, 0xff888888u) != 0) return 3;
    g_auto_cfg = 0;
    struct wp_viewport *vp = wp_viewporter_get_viewport(g_vp_mgr, g_surf);

    /* Stage 0: uncropped 200x200 quadrant buffer (logical 200x200 via viewport default size). */
    struct wl_buffer *qb1 = make_quadrant_buf();
    wl_surface_attach(g_surf, qb1, 0, 0);
    wl_surface_damage(g_surf, 0, 0, 200, 200);
    wl_surface_commit(g_surf);
    flush_now();
    pump_ms(250);
    printf("M10_VP_STAGE0_FULL logical_expected=200x200\n");
    fflush(stdout);

    if (!wait_step("/tmp/m10_vp_step", 1, 15000)) return 4;

    /* Stage 1: crop TR green quadrant (100,0,100x100) -> destination 120x80. */
    wp_viewport_set_source(vp, wl_fixed_from_int(100), wl_fixed_from_int(0), wl_fixed_from_int(100), wl_fixed_from_int(100));
    wp_viewport_set_destination(vp, 120, 80);
    struct wl_buffer *qb2 = make_quadrant_buf();
    wl_surface_attach(g_surf, qb2, 0, 0);
    wl_surface_damage(g_surf, 0, 0, 200, 200);
    wl_surface_commit(g_surf);
    flush_now();
    pump_ms(250);
    printf("M10_VP_STAGE1_CROP dst=120x80 src=(100,0,100,100)\n");
    fflush(stdout);

    if (!wait_step("/tmp/m10_vp_step", 2, 15000)) return 5;

    /* Stage 2: viewport-only commit (set_destination WITHOUT attach) -> logical 160x90, buffer retained. */
    wp_viewport_set_destination(vp, 160, 90);
    wl_surface_commit(g_surf);
    flush_now();
    wl_display_roundtrip(g_dpy);
    pump_ms(250);
    int werr = wl_display_get_error(g_dpy);
    printf("M10_VP_STAGE2_NOATTACH dst=160x90 err=%d\n", werr);
    fflush(stdout);
    if (werr != 0 || display_failed()) return 6;

    if (!wait_step("/tmp/m10_vp_step", 3, 15000)) return 7;
    printf("M10_VP_DONE\n");
    fflush(stdout);
    return 0;
}

/* ---------------- wp_fractional_scale_v1 mode ---------------- */

static uint32_t g_frac_hist[32];
static int g_frac_n = 0;

static void frac_pref(void *d, struct wp_fractional_scale_v1 *fs, uint32_t scaled_120) {
    (void)d; (void)fs;
    if (g_frac_n < 32) g_frac_hist[g_frac_n++] = scaled_120;
    printf("M10_FRAC_PREF %u\n", scaled_120);
    fflush(stdout);
}
static const struct wp_fractional_scale_v1_listener frac_listener = { frac_pref };

static int run_frac(void) {
    if (!g_frac_mgr) return 2;
    if (map_toplevel("m10-frac", 320, 200, 0xffa04020u) != 0) return 3;
    struct wp_fractional_scale_v1 *fs = wp_fractional_scale_manager_v1_get_fractional_scale(g_frac_mgr, g_surf);
    wp_fractional_scale_v1_add_listener(fs, &frac_listener, NULL);
    wl_display_roundtrip(g_dpy);

    long long t0 = now_ms();
    int saw120 = 0, saw180 = 0, saw150 = 0;
    while (now_ms() - t0 < 12000 && !display_failed()) {
        for (int i = 0; i < g_frac_n; i++) {
            if (g_frac_hist[i] == 120) saw120 = 1;
            if (g_frac_hist[i] == 180) saw180 = 1;
            if (g_frac_hist[i] == 150) saw150 = 1;
        }
        if (saw120 && saw180 && saw150) {
            printf("M10_FRAC_UPDATES_OK count=%d\n", g_frac_n);
            fflush(stdout);
            return 0;
        }
        pump_ms(40);
    }
    fprintf(stderr, "frac timed out: 120=%d 180=%d 150=%d\n", saw120, saw180, saw150);
    return 4;
}

/* ---------------- wp_presentation refresh_ns mode ---------------- */

typedef struct {
    int presented;
    int discarded;
    uint32_t refresh_ns;
    uint32_t nsec;
} Pres_Fb;

static void fb_sync_output(void *d, struct wp_presentation_feedback *fb, struct wl_output *o) { (void)d;(void)fb;(void)o; }
static void fb_presented(void *d, struct wp_presentation_feedback *fb, uint32_t sec_hi, uint32_t sec_lo,
                         uint32_t nsec, uint32_t refresh_ns, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    (void)fb; (void)sec_hi; (void)sec_lo; (void)seq_hi; (void)seq_lo; (void)flags;
    Pres_Fb *f = (Pres_Fb *)d;
    f->presented++;
    f->nsec = nsec;
    f->refresh_ns = refresh_ns;
}
static void fb_discarded(void *d, struct wp_presentation_feedback *fb) {
    (void)fb;
    Pres_Fb *f = (Pres_Fb *)d;
    f->discarded++;
}
static const struct wp_presentation_feedback_listener fb_listener = { fb_sync_output, fb_presented, fb_discarded };

static int run_pres(void) {
    if (!g_pres) return 2;
    if (map_toplevel("m10-pres", 320, 200, 0xff2060c0u) != 0) return 3;
    g_auto_cfg = 0;
    Pres_Fb f;
    memset(&f, 0, sizeof(f));
    struct wp_presentation_feedback *fb = wp_presentation_feedback(g_pres, g_surf);
    wp_presentation_feedback_add_listener(fb, &fb_listener, &f);
    commit_color_now(320, 200, 0xff20a060u);
    long long t0 = now_ms();
    while (f.presented == 0 && f.discarded == 0 && now_ms() - t0 < 4000 && !display_failed()) pump_ms(30);
    printf("M10_PRES_RESULT presented=%d discarded=%d refresh=%u nsec=%u\n", f.presented, f.discarded, f.refresh_ns, f.nsec);
    fflush(stdout);
    if (f.presented == 1 && f.discarded == 0 && f.refresh_ns == 8333333u && f.nsec < 1000000000u) return 0;
    return 5;
}

/* ---------------- Window state / minimize / resize mode ---------------- */

static int run_win(void) {
    remove("/tmp/m10_win_step");
    if (map_toplevel("m10-win", 300, 200, 0xff3a78c8u) != 0) return 3;
    long long t0 = now_ms();
    int sent_min = 0, sent_resize = 0;
    while (now_ms() - t0 < 30000 && !g_close_req && !display_failed()) {
        if (g_need_cfg_commit && !display_failed()) {
            g_need_cfg_commit = 0;
            commit_color_now((uint32_t)g_cfg_w, (uint32_t)g_cfg_h, g_win_color);
        }
        int st = read_step_file("/tmp/m10_win_step");
        if (st >= 1 && !sent_min) {
            sent_min = 1;
            xdg_toplevel_set_minimized(g_tl);
            flush_now();
            printf("M10_CLIENT_SET_MINIMIZED\n");
            fflush(stdout);
        }
        if (st >= 3 && !sent_resize) {
            sent_resize = 1;
            xdg_toplevel_resize(g_tl, g_seat, 1, XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT);
            flush_now();
            printf("M10_CLIENT_RESIZE_SENT edges=%u\n", (unsigned)XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT);
            fflush(stdout);
        }
        pump_ms(40);
    }
    const struct wl_interface *piface = NULL;
    int pcode = wl_display_get_protocol_error(g_dpy, &piface, NULL);
    printf("M10_WIN_EXIT close=%d max=%d full=%d werr=%d pcode=%d piface=%s\n", g_close_req, g_saw_max, g_saw_full,
           wl_display_get_error(g_dpy), pcode, piface ? piface->name : "none");
    fflush(stdout);
    return (g_saw_max && g_saw_full) ? 0 : 8;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: m10_client <mode>\n"); return 2; }
    if (client_init() != 0) return 2;
    const char *mode = argv[1];
    int rc = 2;
    if (!strcmp(mode, "vp")) rc = run_vp();
    else if (!strcmp(mode, "vp-dup")) rc = run_vp_dup();
    else if (!strcmp(mode, "vp-badval")) rc = run_vp_badval();
    else if (!strcmp(mode, "vp-badsize")) rc = run_vp_badsize();
    else if (!strcmp(mode, "vp-oob")) rc = run_vp_oob();
    else if (!strcmp(mode, "vp-nosurf")) rc = run_vp_nosurf();
    else if (!strcmp(mode, "frac")) rc = run_frac();
    else if (!strcmp(mode, "pres")) rc = run_pres();
    else if (!strcmp(mode, "win")) rc = run_win();
    else { fprintf(stderr, "unknown mode %s\n", mode); rc = 2; }
    fflush(stdout);
    if (!display_failed()) wl_display_disconnect(g_dpy);
    return rc;
}
