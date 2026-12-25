/* M8 test client: wl_data_device drag-and-drop (icon, enter/leave, drop/finish, role/used-source errors)
 * and ext_session_lock_v1 (lock/unlock lifecycle, lock keyboard focus, commit/null protocol errors).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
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
#include "ext-session-lock-client-protocol.h"

static struct wl_display *g_dpy;
static struct wl_compositor *g_comp;
static struct wl_shm *g_shm;
static struct xdg_wm_base *g_wm_base;
static struct wl_seat *g_seat;
static struct wl_pointer *g_ptr;
static struct wl_keyboard *g_kb;
static struct wl_output *g_out;
static uint32_t g_out_w = 1280, g_out_h = 720;
static struct wl_data_device_manager *g_mgr;
static struct wl_data_device *g_dd;
static struct ext_session_lock_manager_v1 *g_lock_mgr;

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
        while (wl_display_prepare_read(g_dpy) != 0 && !g_dead) wl_display_dispatch_pending(g_dpy);
        if (g_dead) break;
        flush_now();
        int slice = timeout_ms - waited;
        if (slice > 50) slice = 50;
        struct pollfd pfd = { wl_display_get_fd(g_dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, slice);
        waited += slice;
        if (pr < 0) {
            if (errno == EINTR) continue;
            g_dead = 1;
            wl_display_cancel_read(g_dpy);
            break;
        }
        if (pr > 0) {
            if (pfd.revents & (POLLERR | POLLNVAL)) {
                g_dead = 1;
                wl_display_cancel_read(g_dpy);
                break;
            }
            if (wl_display_read_events(g_dpy) < 0) { g_dead = 1; break; }
            if (pfd.revents & POLLHUP) { g_dead = 1; break; }
        } else {
            wl_display_cancel_read(g_dpy);
        }
        wl_display_dispatch_pending(g_dpy);
    }
    return g_dead;
}

static int display_failed(void) {
    if (g_dead || wl_display_get_error(g_dpy) != 0) return 1;
    const struct wl_interface *iface = NULL;
    wl_display_get_protocol_error(g_dpy, &iface, NULL);
    return iface != NULL;
}

static struct wl_buffer *make_buf(uint32_t w, uint32_t h, uint32_t color, uint32_t mark_color, int with_mark) {
    size_t stride = (size_t)w * 4u, size = stride * h;
    int fd = memfd_create("m8buf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c = color;
            if (with_mark && x >= 200 && x < 260 && y >= 200 && y < 260) c = mark_color;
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

/* ---------------- Registry / globals ---------------- */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        g_comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        g_shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, xdg_wm_base_interface.name)) {
        g_wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    } else if (!strcmp(iface, wl_seat_interface.name)) {
        g_seat = wl_registry_bind(r, name, &wl_seat_interface, ver > 4 ? 4 : ver);
    } else if (!strcmp(iface, wl_output_interface.name)) {
        g_out = wl_registry_bind(r, name, &wl_output_interface, ver > 2 ? 2 : ver);
    } else if (!strcmp(iface, wl_data_device_manager_interface.name)) {
        g_mgr = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver > 3 ? 3 : ver);
    } else if (!strcmp(iface, ext_session_lock_manager_v1_interface.name)) {
        g_lock_mgr = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
    }
}
static void reg_global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_global_remove };

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d;(void)o;(void)x;(void)y;(void)pw;(void)ph;(void)sub;(void)mk;(void)md;(void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)d; (void)o; (void)flags; (void)refresh;
    g_out_w = (uint32_t)w;
    g_out_h = (uint32_t)h;
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static const struct wl_output_listener out_listener = { out_geometry, out_mode, out_done, out_scale };

static void wm_base_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
    (void)d;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !g_ptr) g_ptr = wl_seat_get_pointer(s);
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !g_kb) g_kb = wl_seat_get_keyboard(s);
}
static void seat_name(void *d, struct wl_seat *s, const char *name) { (void)d; (void)s; (void)name; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static struct wl_surface *g_kb_focus_surf = NULL;
static int g_kb_enter_count = 0;
static int g_unlock_on_space = 0, g_unlock_sent = 0;
static struct ext_session_lock_v1 *g_lock;

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t sz) {
    (void)d; (void)k; (void)fmt; (void)sz;
    if (fd >= 0) close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf, struct wl_array *keys) {
    (void)d; (void)k; (void)s; (void)keys;
    g_kb_focus_surf = surf;
    g_kb_enter_count++;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf) {
    (void)d; (void)k; (void)s;
    if (g_kb_focus_surf == surf) g_kb_focus_surf = NULL;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t st) {
    (void)d; (void)k; (void)s; (void)t;
    if (g_unlock_on_space && !g_unlock_sent && key == 57 && st == WL_KEYBOARD_KEY_STATE_PRESSED && g_lock) {
        printf("M8_LOCK_KEY_RECEIVED key=%u\n", key);
        fflush(stdout);
        ext_session_lock_v1_unlock_and_destroy(g_lock);
        g_lock = NULL;
        g_unlock_sent = 1;
        printf("M8_UNLOCK_SENT\n");
        fflush(stdout);
        flush_now();
    }
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp) {
    (void)d;(void)k;(void)s;(void)dep;(void)lat;(void)lck;(void)grp;
}
static void kb_rep(void *d, struct wl_keyboard *k, int32_t r, int32_t dly) { (void)d; (void)k; (void)r; (void)dly; }
static const struct wl_keyboard_listener kb_listener = {
    .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_rep,
};

/* ---------------- DND device / offer listeners ---------------- */

static struct wl_data_offer *g_offer = NULL;
static int g_offer_mime_ok = 0;
static uint32_t g_enter_serial = 0;
static int g_dnd_enter_count = 0, g_dnd_leave_count = 0, g_dnd_drop_count = 0;

static void doffer_offer(void *d, struct wl_data_offer *o, const char *mime) {
    (void)d; (void)o;
    if (mime && (!strcmp(mime, "text/plain;charset=utf-8") || !strcmp(mime, "text/plain"))) g_offer_mime_ok = 1;
}
static void doffer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void doffer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener doffer_listener = {
    .offer = doffer_offer, .source_actions = doffer_source_actions, .action = doffer_action,
};

static void dd_data_offer(void *d, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)d; (void)dd;
    g_offer = offer;
    g_offer_mime_ok = 0;
    if (offer) wl_data_offer_add_listener(offer, &doffer_listener, NULL);
}
static void dd_enter(void *d, struct wl_data_device *dd, uint32_t serial, struct wl_surface *surf,
                     wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
    (void)d; (void)dd; (void)surf; (void)x; (void)y;
    if (offer && offer != g_offer) {
        g_offer = offer;
        g_offer_mime_ok = 1;
        wl_data_offer_add_listener(offer, &doffer_listener, NULL);
    }
    g_enter_serial = serial;
    g_dnd_enter_count++;
    printf("M8_DND_ENTER serial=%u mime_ok=%d\n", serial, g_offer_mime_ok);
    fflush(stdout);
    if (g_offer) {
        wl_data_offer_accept(g_offer, serial, "text/plain;charset=utf-8");
        wl_data_offer_set_actions(g_offer,
            WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
            WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    }
}
static void dd_leave(void *d, struct wl_data_device *dd) {
    (void)d; (void)dd;
    g_dnd_leave_count++;
    printf("M8_DND_LEAVE\n");
    fflush(stdout);
}
static void dd_motion(void *d, struct wl_data_device *dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)dd; (void)t; (void)x; (void)y;
}
static void dd_drop(void *d, struct wl_data_device *dd) {
    (void)d; (void)dd;
    g_dnd_drop_count++;
    printf("M8_DND_DROP\n");
    fflush(stdout);
    if (g_offer) {
        wl_data_offer_finish(g_offer);
        wl_data_offer_destroy(g_offer);
        g_offer = NULL;
    }
    flush_now();
}
static void dd_selection(void *d, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)d; (void)dd; (void)offer;
}
static const struct wl_data_device_listener dd_listener = {
    .data_offer = dd_data_offer, .enter = dd_enter, .leave = dd_leave,
    .motion = dd_motion, .drop = dd_drop, .selection = dd_selection,
};

/* ---------------- Data source listener ---------------- */

static void ds_target(void *d, struct wl_data_source *s, const char *mime) { (void)d; (void)s; (void)mime; }
static void ds_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
    (void)d; (void)s; (void)mime;
    if (fd >= 0) close(fd);
}
static void ds_cancelled(void *d, struct wl_data_source *s) {
    (void)d; (void)s;
    printf("M8_DND_CANCELLED\n");
    fflush(stdout);
}
static void ds_dnd_drop_performed(void *d, struct wl_data_source *s) {
    (void)d; (void)s;
    printf("M8_DND_DROP_PERFORMED\n");
    fflush(stdout);
}
static void ds_dnd_finished(void *d, struct wl_data_source *s) {
    (void)d; (void)s;
    printf("M8_DND_FINISHED\n");
    fflush(stdout);
}
static void ds_action(void *d, struct wl_data_source *s, uint32_t action) { (void)d; (void)s; (void)action; }
static const struct wl_data_source_listener ds_listener = {
    .target = ds_target, .send = ds_send, .cancelled = ds_cancelled,
    .dnd_drop_performed = ds_dnd_drop_performed, .dnd_finished = ds_dnd_finished, .action = ds_action,
};

/* ---------------- Shared toplevel helper ---------------- */

struct TWin {
    struct wl_surface *surf;
    struct xdg_surface *xsurf;
    struct xdg_toplevel *top;
    int mapped;
    uint32_t color;
    uint32_t w, h;
};

static void xsurf_configure(void *data, struct xdg_surface *xsurf, uint32_t serial) {
    struct TWin *w = (struct TWin *)data;
    xdg_surface_ack_configure(xsurf, serial);
    if (!w->mapped) {
        struct wl_buffer *b = make_buf(w->w, w->h, w->color, 0, 0);
        if (b) {
            wl_surface_attach(w->surf, b, 0, 0);
            wl_surface_damage(w->surf, 0, 0, (int32_t)w->w, (int32_t)w->h);
            wl_surface_commit(w->surf);
            w->mapped = 1;
            printf("M8_TWIN_MAPPED %ux%u\n", w->w, w->h);
            fflush(stdout);
            flush_now();
        }
    }
}
static const struct xdg_surface_listener xsurf_listener = { xsurf_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
    (void)d; (void)t; (void)w; (void)h; (void)s;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close };

static void setup_twin(struct TWin *w, uint32_t ww, uint32_t hh, uint32_t color) {
    w->w = ww; w->h = hh; w->color = color; w->mapped = 0;
    w->surf = wl_compositor_create_surface(g_comp);
    w->xsurf = xdg_wm_base_get_xdg_surface(g_wm_base, w->surf);
    xdg_surface_add_listener(w->xsurf, &xsurf_listener, w);
    w->top = xdg_surface_get_toplevel(w->xsurf);
    xdg_toplevel_add_listener(w->top, &top_listener, NULL);
    wl_surface_commit(w->surf);
}

static const struct wl_pointer_listener ptr_listener;

static int init_common(int mode) {
    (void)mode;
    g_dpy = wl_display_connect(NULL);
    if (!g_dpy) { fprintf(stderr, "cannot connect to wayland display\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(g_dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(g_dpy);
    if (g_wm_base) xdg_wm_base_add_listener(g_wm_base, &wm_base_listener, NULL);
    if (g_out) wl_output_add_listener(g_out, &out_listener, NULL);
    if (g_seat) {
        wl_seat_add_listener(g_seat, &seat_listener, NULL);
        wl_display_roundtrip(g_dpy);
    }

    if (g_kb) wl_keyboard_add_listener(g_kb, &kb_listener, NULL);
    if (g_mgr && g_seat) {
        g_dd = wl_data_device_manager_get_data_device(g_mgr, g_seat);
        wl_data_device_add_listener(g_dd, &dd_listener, NULL);
    }
    if (!g_ptr && g_seat) g_ptr = wl_seat_get_pointer(g_seat);
    if (g_ptr) wl_pointer_add_listener(g_ptr, &ptr_listener, NULL);
    flush_now();
    return 0;
}

/* Minimal pointer listener with handlers for enter/button used by DND source */
static int g_ptr_enter_count = 0;
static uint32_t g_last_ptr_serial = 100;
static struct wl_surface *g_ptr_focus = NULL;
static struct wl_surface *g_dnd_origin_surf = NULL;
static struct wl_surface *g_dnd_icon_surf = NULL;
static struct wl_data_source *g_dnd_source = NULL;
static struct wl_buffer *g_dnd_icon_buf = NULL;
static int g_drag_started = 0;

static void p_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)x; (void)y;
    g_last_ptr_serial = serial;
    g_ptr_focus = s;
    g_ptr_enter_count++;
}
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)p; (void)s; (void)sf;
    if (g_ptr_focus == sf) g_ptr_focus = NULL;
}
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d;(void)p;(void)t;(void)x;(void)y; }
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) {
    (void)d; (void)p; (void)t;
    g_last_ptr_serial = s;
    if (g_dnd_origin_surf && b == 0x110 && st == WL_POINTER_BUTTON_STATE_PRESSED && !g_drag_started) {
        g_drag_started = 1;
        wl_data_device_start_drag(g_dd, g_dnd_source, g_dnd_origin_surf, g_dnd_icon_surf, s);
        /* Commit icon buffer AFTER start_drag so server observes role 8 on commit. */
        wl_surface_attach(g_dnd_icon_surf, g_dnd_icon_buf, 0, 0);
        wl_surface_damage(g_dnd_icon_surf, 0, 0, 64, 64);
        wl_surface_commit(g_dnd_icon_surf);
        printf("M8_DND_START serial=%u\n", s);
        fflush(stdout);
        flush_now();
    }
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d;(void)p;(void)t;(void)a;(void)v; }
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void p_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void p_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static const struct wl_pointer_listener ptr_listener = {
    .enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis,
    .frame = p_frame, .axis_source = p_axis_source, .axis_discrete = p_axis_discrete, .axis_stop = p_axis_stop,
};

/* ---------------- Mode: dndsrc ---------------- */

static struct TWin g_src_win;
static int run_dndsrc(void) {
    if (init_common(1)) return 2;
    g_dnd_source = wl_data_device_manager_create_data_source(g_mgr);
    wl_data_source_add_listener(g_dnd_source, &ds_listener, NULL);
    wl_data_source_offer(g_dnd_source, "text/plain;charset=utf-8");
    wl_data_source_offer(g_dnd_source, "text/plain");
    wl_data_source_set_actions(g_dnd_source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);

    setup_twin(&g_src_win, 400, 300, 0xffd02828u); /* red origin window */
    g_dnd_origin_surf = g_src_win.surf;

    /* Icon surface (roleless until start_drag) */
    g_dnd_icon_surf = wl_compositor_create_surface(g_comp);
    g_dnd_icon_buf = make_buf(64, 64, 0xff00e5ffu, 0, 0); /* cyan 64x64 */

    flush_now();
    while (!display_failed()) {
        pump_ms(100);
    }
    return 0;
}

/* ---------------- Mode: dnddst ---------------- */

static struct TWin g_dst_win;
static int run_dnddst(void) {
    if (init_common(2)) return 2;
    setup_twin(&g_dst_win, 360, 280, 0xff20b848u); /* green target window */
    flush_now();
    while (!display_failed()) {
        pump_ms(100);
    }
    return 0;
}

/* ---------------- Mode: dndbad (start_drag icon already has role) ---------------- */

static struct TWin g_bad_orig, g_bad_icon;
static int run_dndbad(void) {
    if (init_common(3)) return 2;
    setup_twin(&g_bad_orig, 280, 200, 0xff804020u);
    setup_twin(&g_bad_icon, 80, 60, 0xff406080u); /* has xdg_toplevel role once committed */
    struct wl_data_source *src = wl_data_device_manager_create_data_source(g_mgr);
    wl_data_source_offer(src, "text/plain");

    for (int i = 0; i < 50 && (!g_bad_orig.mapped || !g_bad_icon.mapped) && !display_failed(); i++) {
        pump_ms(50);
    }
    pump_ms(200);
    if (display_failed()) { fprintf(stderr, "dndbad failed before start_drag\n"); return 3; }

    wl_data_device_start_drag(g_dd, src, g_bad_orig.surf, g_bad_icon.surf, g_last_ptr_serial);
    for (int i = 0; i < 40 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M8_DND_ICON_ROLE_ERR err=%d iface=%s\n", wl_display_get_error(g_dpy), iface ? iface->name : "unknown");
        fflush(stdout);
        return 0;
    }
    fprintf(stderr, "dndbad: expected ROLE protocol error\n");
    return 8;
}

/* ---------------- Mode: dndused (source reused in set_selection and start_drag) ---------------- */

static struct TWin g_used_orig;
static int run_dndused(void) {
    if (init_common(4)) return 2;
    setup_twin(&g_used_orig, 280, 200, 0xffa05020u);
    struct wl_data_source *src = wl_data_device_manager_create_data_source(g_mgr);
    wl_data_source_offer(src, "text/plain");
    for (int i = 0; i < 50 && !g_used_orig.mapped && !display_failed(); i++) pump_ms(50);
    pump_ms(100);
    if (display_failed()) return 3;

    wl_data_device_set_selection(g_dd, src, g_last_ptr_serial);
    flush_now();
    pump_ms(150);
    wl_data_device_start_drag(g_dd, src, g_used_orig.surf, NULL, g_last_ptr_serial + 1);
    for (int i = 0; i < 40 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M8_DND_USED_SOURCE_ERR err=%d iface=%s\n", wl_display_get_error(g_dpy), iface ? iface->name : "unknown");
        fflush(stdout);
        return 0;
    }
    fprintf(stderr, "dndused: expected USED_SOURCE protocol error\n");
    return 8;
}

/* ---------------- Lock surface handling ---------------- */

static struct ext_session_lock_surface_v1 *g_lsurf_obj = NULL;
static struct wl_surface *g_lsurf = NULL;
static int g_lock_cfg_count = 0;
static int g_lock_mode_ack_only = 0; /* locknull: ack but commit NULL buffer */

static void lsurf_configure(void *d, struct ext_session_lock_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    (void)d;
    g_lock_cfg_count++;
    ext_session_lock_surface_v1_ack_configure(ls, serial);
    uint32_t bw = w ? w : g_out_w, bh = h ? h : g_out_h;
    if (g_lock_mode_ack_only) {
        /* Intentionally commit with no buffer attached -> NULL_BUFFER error */
        wl_surface_commit(g_lsurf);
        flush_now();
        return;
    }
    struct wl_buffer *b = make_buf(bw, bh, 0xff1040e0u, 0xff00ff40u, 1); /* blue + green patch at (200..260) */
    if (b) {
        wl_surface_attach(g_lsurf, b, 0, 0);
        wl_surface_damage(g_lsurf, 0, 0, (int32_t)bw, (int32_t)bh);
        wl_surface_commit(g_lsurf);
        printf("M8_LOCK_SURFACE_MAPPED %ux%u\n", bw, bh);
        fflush(stdout);
        flush_now();
    }
}
static const struct ext_session_lock_surface_v1_listener lsurf_listener = { lsurf_configure };

static int g_got_locked_event = 0, g_got_finished_event = 0;

static void lock_locked(void *d, struct ext_session_lock_v1 *l) {
    (void)d; (void)l;
    g_got_locked_event = 1;
    printf("M8_LOCKED_EVENT\n");
    fflush(stdout);
    if (!g_lsurf_obj && g_out) {
        g_lsurf = wl_compositor_create_surface(g_comp);
        g_lsurf_obj = ext_session_lock_v1_get_lock_surface(g_lock, g_lsurf, g_out);
        ext_session_lock_surface_v1_add_listener(g_lsurf_obj, &lsurf_listener, NULL);
        flush_now();
    }
}
static void lock_finished(void *d, struct ext_session_lock_v1 *l) {
    (void)d; (void)l;
    g_got_finished_event = 1;
    printf("M8_LOCK_FINISHED_EVENT\n");
    fflush(stdout);
}
static const struct ext_session_lock_v1_listener lock_listener = { lock_locked, lock_finished };

/* ---------------- Mode: lock (full lock/unlock + keyboard unlock via KEY_SPACE) ---------------- */

static int run_lock(void) {
    if (init_common(5)) return 2;
    if (!g_lock_mgr || !g_out) { fprintf(stderr, "missing lock manager or output\n"); return 3; }
    g_unlock_on_space = 1;
    g_lock = ext_session_lock_manager_v1_lock(g_lock_mgr);
    ext_session_lock_v1_add_listener(g_lock, &lock_listener, NULL);
    flush_now();

    while (!display_failed()) {
        pump_ms(100);
    }
    return 0;
}

/* ---------------- Mode: lockcommit (commit before ack_configure) ---------------- */

static int run_lockcommit(void) {
    if (init_common(6)) return 2;
    if (!g_lock_mgr || !g_out) return 3;
    g_lock = ext_session_lock_manager_v1_lock(g_lock_mgr);
    ext_session_lock_v1_add_listener(g_lock, &lock_listener, NULL);
    g_lsurf = wl_compositor_create_surface(g_comp);
    g_lsurf_obj = ext_session_lock_v1_get_lock_surface(g_lock, g_lsurf, g_out);
    ext_session_lock_surface_v1_add_listener(g_lsurf_obj, &lsurf_listener, NULL);

    /* Attach and commit BEFORE first configure is acked */
    uint32_t bw = 1280, bh = 720;
    struct wl_buffer *b = make_buf(bw, bh, 0xff1040e0u, 0, 0);
    if (b) {
        wl_surface_attach(g_lsurf, b, 0, 0);
        wl_surface_damage(g_lsurf, 0, 0, (int32_t)bw, (int32_t)bh);
        wl_surface_commit(g_lsurf);
    }
    for (int i = 0; i < 40 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M8_LOCK_COMMIT_BEFORE_ACK_ERR err=%d iface=%s\n", wl_display_get_error(g_dpy), iface ? iface->name : "unknown");
        fflush(stdout);
        return 0;
    }
    fprintf(stderr, "lockcommit: expected commit_before_first_ack error\n");
    return 8;
}

/* ---------------- Mode: locknull (NULL buffer commit after ack_configure) ---------------- */

static int run_locknull(void) {
    if (init_common(7)) return 2;
    if (!g_lock_mgr || !g_out) return 3;
    g_lock_mode_ack_only = 1;
    g_lock = ext_session_lock_manager_v1_lock(g_lock_mgr);
    ext_session_lock_v1_add_listener(g_lock, &lock_listener, NULL);
    /* Create lock surface immediately so server sends configure even before locked */
    g_lsurf = wl_compositor_create_surface(g_comp);
    g_lsurf_obj = ext_session_lock_v1_get_lock_surface(g_lock, g_lsurf, g_out);
    ext_session_lock_surface_v1_add_listener(g_lsurf_obj, &lsurf_listener, NULL);
    flush_now();

    for (int i = 0; i < 40 && !display_failed(); i++) pump_ms(50);
    if (display_failed()) {
        const struct wl_interface *iface = NULL;
        wl_display_get_protocol_error(g_dpy, &iface, NULL);
        printf("M8_LOCK_NULL_BUFFER_ERR err=%d iface=%s\n", wl_display_get_error(g_dpy), iface ? iface->name : "unknown");
        fflush(stdout);
        return 0;
    }
    fprintf(stderr, "locknull: expected null_buffer error\n");
    return 8;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: m8_client <dndsrc|dnddst|dndbad|dndused|lock|lockcommit|locknull>\n");
        return 64;
    }
    const char *m = argv[1];
    if (!strcmp(m, "dndsrc")) return run_dndsrc();
    if (!strcmp(m, "dnddst")) return run_dnddst();
    if (!strcmp(m, "dndbad")) return run_dndbad();
    if (!strcmp(m, "dndused")) return run_dndused();
    if (!strcmp(m, "lock")) return run_lock();
    if (!strcmp(m, "lockcommit")) return run_lockcommit();
    if (!strcmp(m, "locknull")) return run_locknull();
    return 64;
}
