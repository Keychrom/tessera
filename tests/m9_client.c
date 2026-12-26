/* M9 test client:
 *  - pres:     wp_presentation v2 (clock_id, feedback, sync_output, presented timestamps/seq/vsync, superseded & null-commit discarded)
 *  - scale:    integer buffer_scale=2 HiDPI sharpness + wp_fractional_scale_v1 preferred_scale and fractional logical sizing
 *  - fracdup:  duplicate get_fractional_scale on one surface -> fractional_scale_exists protocol error
 *  - xdgstate: xdg_toplevel min/max size double-buffering + set/unset maximized and fullscreen configure states/sizes
 *  - badsize:  set_min_size > max_size -> xdg_toplevel.invalid_size protocol error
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
static uint32_t g_out_w = 1280, g_out_h = 720;
static struct wp_presentation *g_pres;
static struct wp_fractional_scale_manager_v1 *g_frac_mgr;
static struct wp_viewporter *g_vp_mgr;

static int g_dead = 0;

static uint32_t g_clock_id = 0;
static int g_clock_id_got = 0;
static void pres_clock_id(void *d, struct wp_presentation *p, uint32_t clk_id);
static const struct wp_presentation_listener pres_listener = { pres_clock_id };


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

static struct wl_buffer *make_buf(uint32_t w, uint32_t h, uint32_t color,
                                  uint32_t mark_color, int with_mark, int sharp_1px_line) {
    size_t stride = (size_t)w * 4u, size = stride * h;
    int fd = memfd_create("m9buf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c = color;
            if (with_mark && x >= 400 && x < 500 && y >= 400 && y < 500) c = mark_color;
            /* 1-physical-pixel vertical red line at x=101: a CPU subsampler stepping by 2
               samples even x only and drops it; full-resolution texture keeps it. */
            if (sharp_1px_line && x == 101) c = 0xffff1e1eu;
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

/* ---------------- Registry ---------------- */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        g_comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        g_shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, xdg_wm_base_interface.name)) {
        g_wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    } else if (!strcmp(iface, wl_output_interface.name)) {
        if (!g_out) g_out = wl_registry_bind(r, name, &wl_output_interface, ver > 2 ? 2 : ver);
    } else if (!strcmp(iface, wp_presentation_interface.name)) {
        g_pres = wl_registry_bind(r, name, &wp_presentation_interface, ver > 2 ? 2 : ver);
        wp_presentation_add_listener(g_pres, &pres_listener, NULL);
    } else if (!strcmp(iface, wp_fractional_scale_manager_v1_interface.name)) {
        g_frac_mgr = wl_registry_bind(r, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (!strcmp(iface, wp_viewporter_interface.name)) {
        g_vp_mgr = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    }
}
static void reg_global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_global_remove };

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d;(void)o;(void)x;(void)y;(void)pw;(void)ph;(void)sub;(void)mk;(void)md;(void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)d; (void)o; (void)flags; (void)refresh;
    g_out_w = (uint32_t)w; g_out_h = (uint32_t)h;
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static const struct wl_output_listener out_listener = { out_geometry, out_mode, out_done, out_scale };

static void wm_base_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static int init_common(void) {
    g_dpy = wl_display_connect(NULL);
    if (!g_dpy) { fprintf(stderr, "wl_display_connect failed\n"); return -1; }
    struct wl_registry *reg = wl_display_get_registry(g_dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(g_dpy);
    if (!g_comp || !g_shm || !g_wm_base) {
        fprintf(stderr, "missing core globals\n");
        return -1;
    }
    if (g_out) wl_output_add_listener(g_out, &out_listener, NULL);
    xdg_wm_base_add_listener(g_wm_base, &wm_base_listener, NULL);
    wl_display_roundtrip(g_dpy);
    return 0;
}

/* ---------------- xdg toplevel helpers ---------------- */

static struct wl_surface *g_surf;
static struct xdg_surface *g_xs;
static struct xdg_toplevel *g_tl;
static int g_cfg_w = 0, g_cfg_h = 0;
static uint32_t g_cfg_serial = 0;
static int g_cfg_tiled = 0, g_cfg_max = 0, g_cfg_full = 0, g_cfg_act = 0;
static uint32_t g_tl_cfg_count = 0;
static int g_xs_cfg_count = 0;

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
    g_tl_cfg_count++;
}
static void tl_close(void *d, struct xdg_toplevel *tl) { (void)d; (void)tl; }
static void tl_configure_bounds(void *d, struct xdg_toplevel *tl, int32_t w, int32_t h) { (void)d;(void)tl;(void)w;(void)h; }
static void tl_wm_capabilities(void *d, struct xdg_toplevel *tl, struct wl_array *caps) { (void)d;(void)tl;(void)caps; }
static const struct xdg_toplevel_listener tl_listener = {
    tl_configure, tl_close, tl_configure_bounds, tl_wm_capabilities,
};

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(xs, serial);
    g_cfg_serial = serial;
    g_xs_cfg_count++;
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static int map_toplevel(const char *title, uint32_t init_w, uint32_t init_h, uint32_t color) {
    g_surf = wl_compositor_create_surface(g_comp);
    g_xs = xdg_wm_base_get_xdg_surface(g_wm_base, g_surf);
    xdg_surface_add_listener(g_xs, &xs_listener, NULL);
    g_tl = xdg_surface_get_toplevel(g_xs);
    xdg_toplevel_add_listener(g_tl, &tl_listener, NULL);
    xdg_toplevel_set_title(g_tl, title);
    xdg_toplevel_set_app_id(g_tl, "tessera-m9");
    wl_surface_commit(g_surf);
    flush_now();

    long long t0 = now_ms();
    while (g_xs_cfg_count == 0 && now_ms() - t0 < 2500) pump_ms(50);
    if (g_xs_cfg_count == 0) return -1;

    uint32_t bw = g_cfg_w > 0 ? (uint32_t)g_cfg_w : init_w;
    uint32_t bh = g_cfg_h > 0 ? (uint32_t)g_cfg_h : init_h;
    struct wl_buffer *b = make_buf(bw, bh, color, 0, 0, 0);
    if (!b) return -1;
    wl_surface_attach(g_surf, b, 0, 0);
    wl_surface_damage(g_surf, 0, 0, (int32_t)bw, (int32_t)bh);
    wl_surface_commit(g_surf);
    flush_now();
    pump_ms(150);
    return display_failed() ? -1 : 0;
}

static void commit_color(uint32_t w, uint32_t h, uint32_t color, uint32_t mark, int mark_on, int line_on) {
    struct wl_buffer *b = make_buf(w, h, color, mark, mark_on, line_on);
    if (!b) return;
    wl_surface_attach(g_surf, b, 0, 0);
    wl_surface_damage(g_surf, 0, 0, (int32_t)w, (int32_t)h);
    wl_surface_commit(g_surf);
    flush_now();
}

/* ---------------- Mode: pres ---------------- */

typedef struct {
    int used;
    int sync_out;
    int presented;
    int discarded;
    uint32_t sec_hi, sec_lo, nsec, refresh_ns, seq_hi, seq_lo, flags;
} Fb_Rec;

static Fb_Rec g_fb[64];
static int g_fb_next = 0;

static void pres_clock_id(void *d, struct wp_presentation *p, uint32_t clk_id) {
    (void)d; (void)p;
    g_clock_id = clk_id;
    g_clock_id_got = 1;
}

static void fb_sync_output(void *d, struct wp_presentation_feedback *fb, struct wl_output *o) {
    (void)fb; (void)o;
    Fb_Rec *r = (Fb_Rec *)d;
    if (r) r->sync_out++;
}
static void fb_presented(void *d, struct wp_presentation_feedback *fb,
                         uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec,
                         uint32_t refresh_ns, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    (void)fb;
    Fb_Rec *r = (Fb_Rec *)d;
    if (!r) return;
    r->presented++;
    r->sec_hi = sec_hi; r->sec_lo = sec_lo; r->nsec = nsec;
    r->refresh_ns = refresh_ns; r->seq_hi = seq_hi; r->seq_lo = seq_lo; r->flags = flags;
}
static void fb_discarded(void *d, struct wp_presentation_feedback *fb) {
    (void)fb;
    Fb_Rec *r = (Fb_Rec *)d;
    if (r) r->discarded++;
}
static const struct wp_presentation_feedback_listener fb_listener = {
    fb_sync_output, fb_presented, fb_discarded,
};

static Fb_Rec *new_fb(void) {
    Fb_Rec *r = &g_fb[g_fb_next++];
    memset(r, 0, sizeof(*r));
    r->used = 1;
    struct wp_presentation_feedback *f = wp_presentation_feedback(g_pres, g_surf);
    wp_presentation_feedback_add_listener(f, &fb_listener, r);
    return r;
}

static int run_pres(void) {
    if (!g_pres || !g_frac_mgr) { fprintf(stderr, "missing presentation or frac global\n"); return 2; }
    wl_display_roundtrip(g_dpy);
    if (!g_clock_id_got || g_clock_id != (uint32_t)CLOCK_MONOTONIC) {
        fprintf(stderr, "bad clock_id got=%d id=%u\n", g_clock_id_got, g_clock_id);
        return 3;
    }
    if (map_toplevel("m9-pres", 400, 300, 0xffe02828u) != 0) {
        fprintf(stderr, "pres toplevel failed to map\n");
        return 4;
    }
    // 1) Normal commit + feedback -> presented
    Fb_Rec *f1 = new_fb();
    commit_color(400, 300, 0xff28d050u, 0, 0, 0);
    flush_now();
    long long t0 = now_ms();
    while (f1->presented == 0 && f1->discarded == 0 && now_ms() - t0 < 3000 && !display_failed()) pump_ms(50);
    if (f1->presented != 1 || f1->discarded != 0 || f1->sync_out != 1) {
        fprintf(stderr, "f1 bad: presented=%d discarded=%d sync=%d\n", f1->presented, f1->discarded, f1->sync_out);
        return 5;
    }
    uint64_t sec1 = ((uint64_t)f1->sec_hi << 32) | f1->sec_lo;
    uint64_t seq1 = ((uint64_t)f1->seq_hi << 32) | f1->seq_lo;
    struct timespec tsn;
    clock_gettime(CLOCK_MONOTONIC, &tsn);
    long long diff_s = (long long)sec1 - (long long)tsn.tv_sec;
    if (f1->nsec >= 1000000000u || f1->refresh_ns == 0 ||
        !(f1->flags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC) || llabs(diff_s) > 10 || seq1 == 0) {
        fprintf(stderr, "f1 timestamp/flags invalid: nsec=%u refresh=%u flags=%x diff_s=%lld seq=%llu\n",
                f1->nsec, f1->refresh_ns, f1->flags, diff_s, (unsigned long long)seq1);
        return 6;
    }

    // 2) Superseded before present -> discarded; newer commit presented
    int supersede_ok = 0;
    for (int attempt = 0; attempt < 4 && !supersede_ok && !display_failed(); attempt++) {
        Fb_Rec *fa = new_fb();
        commit_color(400, 300, 0xff3030c0u, 0, 0, 0);
        Fb_Rec *fb_rec = new_fb();
        commit_color(400, 300, 0xffe0c028u, 0, 0, 0);
        flush_now();
        long long t1 = now_ms();
        while ((fb_rec->presented == 0 || fa->discarded == 0) && now_ms() - t1 < 2000 && !display_failed()) pump_ms(25);
        pump_ms(80);
        if (fa->discarded == 1 && fa->presented == 0 && fb_rec->presented == 1 && fb_rec->discarded == 0) {
            uint64_t seqb = ((uint64_t)fb_rec->seq_hi << 32) | fb_rec->seq_lo;
            if (fb_rec->sync_out == 1 && seqb > seq1) supersede_ok = 1;
        }
    }
    // Track whether any discarded occurred during supersede commits (or force a separate guaranteed discard below)
    int total_discarded = 0;
    for (int i = 0; i < g_fb_next; i++) total_discarded += g_fb[i].discarded;
    if (!supersede_ok || total_discarded < 1) {
        fprintf(stderr, "supersede failed: ok=%d discarded_total=%d\n", supersede_ok, total_discarded);
        return 7;
    }

    // 3) NULL buffer commit with feedback -> discarded immediately
    Fb_Rec *fnull = new_fb();
    wl_surface_attach(g_surf, NULL, 0, 0);
    wl_surface_commit(g_surf);
    flush_now();
    t0 = now_ms();
    while (fnull->discarded == 0 && now_ms() - t0 < 2000 && !display_failed()) pump_ms(25);
    if (fnull->discarded != 1 || fnull->presented != 0) {
        fprintf(stderr, "null commit feedback not discarded: disc=%d pres=%d\n", fnull->discarded, fnull->presented);
        return 8;
    }

    int pres_total = 0, disc_total = 0;
    for (int i = 0; i < g_fb_next; i++) { pres_total += g_fb[i].presented; disc_total += g_fb[i].discarded; }
    printf("M9_PRES_OK clock_id=%u presented=%d discarded=%d seq1=%llu\n",
           g_clock_id, pres_total, disc_total, (unsigned long long)seq1);
    fflush(stdout);
    return 0;
}

/* ---------------- Mode: scale & fracdup ---------------- */

static uint32_t g_pref_scale = 0;
static int g_pref_scale_count = 0;
static void frac_pref_scale(void *d, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)d; (void)fs;
    g_pref_scale = scale;
    g_pref_scale_count++;
}
static const struct wp_fractional_scale_v1_listener frac_s_listener = { frac_pref_scale };

static int read_step_file(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    int v = -1;
    if (fscanf(fp, "%d", &v) != 1) v = -1;
    fclose(fp);
    return v;
}

static int run_scale(void) {
    if (!g_frac_mgr) { fprintf(stderr, "no fractional scale manager\n"); return 2; }
    remove("/tmp/m9_scale_step");
    // Stage 0: integer buffer_scale=2 -> 600x600 physical, 300x300 logical.
    // Blue background + 1px red line at physical x=101 + yellow block at (400..500,400..500).
    if (map_toplevel("m9-hidpi", 300, 300, 0xff1e32e6u) != 0) {
        fprintf(stderr, "scale initial map failed\n");
        return 3;
    }
    // Re-attach at logical 300x300 (client-chosen size 600x600 physical)
    wl_surface_set_buffer_scale(g_surf, 2);
    struct wl_buffer *b0 = make_buf(600, 600, 0xff1e32e6u, 0xfff0dc14u, 1, 1);
    wl_surface_attach(g_surf, b0, 0, 0);
    wl_surface_damage(g_surf, 0, 0, 600, 600);
    wl_surface_commit(g_surf);
    flush_now();
    pump_ms(200);
    printf("M9_HIDPI_MAPPED cfg=%dx%d\n", g_cfg_w, g_cfg_h);
    fflush(stdout);

    // Wait for step >= 1 from compositor (poll file without busy loop)
    long long t0 = now_ms();
    while (read_step_file("/tmp/m9_scale_step") < 1 && now_ms() - t0 < 20000 && !display_failed()) pump_ms(40);
    if (read_step_file("/tmp/m9_scale_step") < 1) {
        fprintf(stderr, "scale timed out waiting for step 1\n");
        return 4;
    }

    // Stage 1: fractional scale preferred_scale -> attach 600x450 physical for 400x300 logical at 1.5x
    wl_surface_set_buffer_scale(g_surf, 1);
    struct wp_fractional_scale_v1 *fs = wp_fractional_scale_manager_v1_get_fractional_scale(g_frac_mgr, g_surf);
    wp_fractional_scale_v1_add_listener(fs, &frac_s_listener, NULL);
    wl_display_roundtrip(g_dpy);
    if (g_pref_scale_count == 0 || g_pref_scale != 180) {
        fprintf(stderr, "fractional preferred_scale unexpected: count=%d pref=%u\n", g_pref_scale_count, g_pref_scale);
        return 5;
    }
    printf("M9_FRAC_PREF scale=%u\n", g_pref_scale);
    fflush(stdout);

    if (!g_vp_mgr) { fprintf(stderr, "no viewporter global for fractional destination\n"); return 6; }
    struct wp_viewport *vp = wp_viewporter_get_viewport(g_vp_mgr, g_surf);
    wp_viewport_set_destination(vp, 400, 300);
    struct wl_buffer *b1 = make_buf(600, 450, 0xffd228d2u, 0, 0, 0);
    wl_surface_attach(g_surf, b1, 0, 0);
    wl_surface_damage(g_surf, 0, 0, 600, 450);
    wl_surface_commit(g_surf);
    flush_now();
    pump_ms(200);
    printf("M9_FRAC_COMMITTED phys=600x450 logical_expected=400x300\n");
    fflush(stdout);

    // Stage 2: compositor writes 2 -> destroy surface cleanly so it leaves the screen
    long long t1 = now_ms();
    while (read_step_file("/tmp/m9_scale_step") < 2 && now_ms() - t1 < 20000 && !display_failed()) pump_ms(40);
    wp_viewport_destroy(vp);
    xdg_toplevel_destroy(g_tl);
    xdg_surface_destroy(g_xs);
    wl_surface_destroy(g_surf);
    flush_now();
    pump_ms(100);
    printf("M9_SCALE_EXIT\n");
    fflush(stdout);
    return 0;
}

static int run_fracdup(void) {
    if (!g_frac_mgr) { fprintf(stderr, "no fractional scale manager\n"); return 2; }
    if (map_toplevel("m9-fracdup", 320, 240, 0xff404040u) != 0) return 3;
    struct wp_fractional_scale_v1 *fs1 = wp_fractional_scale_manager_v1_get_fractional_scale(g_frac_mgr, g_surf);
    struct wp_fractional_scale_v1 *fs2 = wp_fractional_scale_manager_v1_get_fractional_scale(g_frac_mgr, g_surf);
    (void)fs1; (void)fs2;
    wl_display_flush(g_dpy);
    for (int i = 0; i < 60 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        int code = wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M9_FRAC_DUP_ERR code=%d iface=%s\n", code, iface ? iface->name : "unknown");
        fflush(stdout);
        if (code == WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS && iface &&
            strcmp(iface->name, wp_fractional_scale_manager_v1_interface.name) == 0) return 0;
        return 4;
    }
    fprintf(stderr, "fracdup: expected fractional_scale_exists error\n");
    return 5;
}

/* ---------------- Mode: xdgstate & badsize ---------------- */

static int read_xdg_step(void) {
    return read_step_file("/tmp/m9_xdg_step");
}

static int wait_cfg_pred(int want_max, int want_full, int want_tiled, int timeout_ms, uint32_t *cfg_id_out) {
    static uint32_t last_seen_count = 0;
    long long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms && !display_failed()) {
        if (g_tl_cfg_count != last_seen_count || last_seen_count == 0) {
            int ok = (want_max < 0 || g_cfg_max == want_max) &&
                     (want_full < 0 || g_cfg_full == want_full) &&
                     (want_tiled < 0 || g_cfg_tiled == want_tiled);
            if (ok) {
                last_seen_count = g_tl_cfg_count;
                *cfg_id_out = g_tl_cfg_count;
                return 1;
            }
            last_seen_count = g_tl_cfg_count;
        }
        pump_ms(25);
    }
    return 0;
}

static int run_xdgstate(void) {
    remove("/tmp/m9_xdg_step");
    if (map_toplevel("m9-xdgstate", 640, 480, 0xffe6821eu) != 0) {
        fprintf(stderr, "xdgstate initial map failed\n");
        return 2;
    }
    printf("M9_XDG_INITIAL cfg=%dx%d max=%d full=%d tiled=%d\n", g_cfg_w, g_cfg_h, g_cfg_max, g_cfg_full, g_cfg_tiled);
    fflush(stdout);

    int cur_step = 0;
    uint32_t cid = 0;
    long long start = now_ms();
    while (cur_step < 5 && now_ms() - start < 60000 && !display_failed()) {
        int target = read_xdg_step();
        if (target <= cur_step) { pump_ms(30); continue; }

        if (target >= 1 && cur_step == 0) {
            xdg_toplevel_set_min_size(g_tl, 400, 300);
            xdg_toplevel_set_max_size(g_tl, 1000, 900);
            wl_surface_commit(g_surf);
            flush_now();
            pump_ms(200);
            printf("M9_XDG_STEP1_DONE minmax_set\n");
            fflush(stdout);
            cur_step = 1;
        } else if (target >= 2 && cur_step == 1) {
            // Apply size hints to clamp a tiny requested size too? Client asks maximize next.
            xdg_toplevel_set_maximized(g_tl);
            flush_now();
            if (!wait_cfg_pred(1, 0, 0, 2500, &cid)) {
                fprintf(stderr, "did not get MAXIMIZED configure (max=%d full=%d tiled=%d)\n", g_cfg_max, g_cfg_full, g_cfg_tiled);
                return 3;
            }
            commit_color((uint32_t)g_cfg_w, (uint32_t)g_cfg_h, 0xff14d2dcu, 0xffffe028u, 1, 0);
            pump_ms(250);
            printf("M9_XDG_STEP2_DONE cfg=%dx%d max=%d full=%d tiled=%d\n", g_cfg_w, g_cfg_h, g_cfg_max, g_cfg_full, g_cfg_tiled);
            fflush(stdout);
            cur_step = 2;
        } else if (target >= 3 && cur_step == 2) {
            xdg_toplevel_set_fullscreen(g_tl, NULL);
            flush_now();
            if (!wait_cfg_pred(0, 1, 0, 2500, &cid)) {
                fprintf(stderr, "did not get FULLSCREEN configure (max=%d full=%d tiled=%d)\n", g_cfg_max, g_cfg_full, g_cfg_tiled);
                return 4;
            }
            commit_color((uint32_t)g_cfg_w, (uint32_t)g_cfg_h, 0xffe628aau, 0xff28e0a0u, 1, 0);
            pump_ms(250);
            printf("M9_XDG_STEP3_DONE cfg=%dx%d max=%d full=%d tiled=%d\n", g_cfg_w, g_cfg_h, g_cfg_max, g_cfg_full, g_cfg_tiled);
            fflush(stdout);
            cur_step = 3;
        } else if (target >= 4 && cur_step == 3) {
            xdg_toplevel_unset_fullscreen(g_tl);
            flush_now();
            // After unset, states may include MAXIMIZED (restored) or TILED; check tiled first.
            if (!wait_cfg_pred(-1, 0, 1, 2500, &cid)) {
                fprintf(stderr, "did not get TILED non-fullscreen configure (max=%d full=%d tiled=%d)\n", g_cfg_max, g_cfg_full, g_cfg_tiled);
                return 5;
            }
            commit_color((uint32_t)g_cfg_w, (uint32_t)g_cfg_h, 0xffe6821eu, 0, 0, 0);
            pump_ms(200);
            printf("M9_XDG_STEP4_DONE cfg=%dx%d max=%d full=%d tiled=%d\n", g_cfg_w, g_cfg_h, g_cfg_max, g_cfg_full, g_cfg_tiled);
            fflush(stdout);
            cur_step = 4;
        } else if (target >= 5 && cur_step == 4) {
            xdg_toplevel_set_maximized(g_tl);
            flush_now();
            wait_cfg_pred(1, 0, 0, 2000, &cid);
            xdg_toplevel_unset_maximized(g_tl);
            flush_now();
            if (!wait_cfg_pred(0, 0, 1, 2500, &cid)) {
                fprintf(stderr, "did not get unmaximized TILED configure (max=%d full=%d tiled=%d)\n", g_cfg_max, g_cfg_full, g_cfg_tiled);
                return 6;
            }
            commit_color((uint32_t)g_cfg_w, (uint32_t)g_cfg_h, 0xffe6821eu, 0, 0, 0);
            pump_ms(200);
            printf("M9_XDG_STEP5_DONE cfg=%dx%d max=%d full=%d tiled=%d\n", g_cfg_w, g_cfg_h, g_cfg_max, g_cfg_full, g_cfg_tiled);
            fflush(stdout);
            cur_step = 5;
        }
    }
    return cur_step == 5 ? 0 : 7;
}

static int run_badsize(void) {
    if (map_toplevel("m9-badsize", 400, 300, 0xff444444u) != 0) return 2;
    xdg_toplevel_set_max_size(g_tl, 300, 200);
    xdg_toplevel_set_min_size(g_tl, 400, 300); /* min > max -> invalid_size */
    wl_display_flush(g_dpy);
    for (int i = 0; i < 40 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        int code = wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M9_BADSIZE_ERR code=%d iface=%s\n", code, iface ? iface->name : "unknown");
        fflush(stdout);
        if (code == XDG_TOPLEVEL_ERROR_INVALID_SIZE && iface &&
            strcmp(iface->name, xdg_toplevel_interface.name) == 0) return 0;
        return 4;
    }
    fprintf(stderr, "badsize: expected invalid_size error\n");
    return 5;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: m9_client <pres|scale|fracdup|xdgstate|badsize>\n"); return 2; }
    const char *mode = argv[1];
    if (init_common() != 0) return 2;

    if (!strcmp(mode, "pres")) return run_pres();
    if (!strcmp(mode, "scale")) return run_scale();
    if (!strcmp(mode, "fracdup")) return run_fracdup();
    if (!strcmp(mode, "xdgstate")) return run_xdgstate();
    if (!strcmp(mode, "badsize")) return run_badsize();
    fprintf(stderr, "unknown mode %s\n", mode);
    return 2;
}
