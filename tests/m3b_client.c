/* M3b verification client:
 *   subsurface  -> xdg_toplevel (dark blue 400x300) with desync subsurface (green 120x80) at (50,40)
 *   ime-client  -> xdg_toplevel with zwp_text_input_v3 enabled; logs preedit/commit/done strings
 */
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/mman.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm_base;
static struct zwp_text_input_manager_v3 *timgr;
static struct zwp_input_method_manager_v2 *immgr;
static int configured = 0;
static uint32_t last_done_serial = 0;
static int enabled_flag = 0;

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data; (void)ver;
    if (!strcmp(iface, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name)) seat = wl_registry_bind(r, name, &wl_seat_interface, 3);
    else if (!strcmp(iface, xdg_wm_base_interface.name)) wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, zwp_text_input_manager_v3_interface.name)) timgr = wl_registry_bind(r, name, &zwp_text_input_manager_v3_interface, 1);
    else if (!strcmp(iface, zwp_input_method_manager_v2_interface.name)) immgr = wl_registry_bind(r, name, &zwp_input_method_manager_v2_interface, 1);
}
static void reg_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_global, reg_rm };
static struct wl_subcompositor *subcomp_global;
static void reg_sub(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    reg_global(d, r, name, iface, ver);
    if (!strcmp(iface, wl_subcompositor_interface.name)) subcomp_global = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
}
static const struct wl_registry_listener reg_sub_l = { reg_sub, reg_rm };

static struct wl_buffer *make_buf(uint32_t w, uint32_t h, uint32_t argb) {
    size_t size = w * h * 4;
    int fd = memfd_create("m3bbuf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size)) return NULL;
    uint32_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (size_t i = 0; i < w * h; i++) p[i] = argb;
    munmap(p, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    close(fd);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, (int32_t)w, (int32_t)h, (int32_t)(w * 4), WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    return b;
}

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(xs, serial);
    configured = 1;
}
static const struct xdg_surface_listener xs_l = { xs_configure };

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
    (void)d; (void)t; (void)w; (void)h; (void)states;
}
static void tl_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener tl_l = { tl_configure, tl_close };

/* hiragana */
static struct wl_surface *ti_root_surf = NULL;
static void ti_enter(void *d, struct zwp_text_input_v3 *ti, struct wl_surface *s) {
    (void)d; (void)ti; (void)s;
    printf("TI_ENTER\n"); fflush(stdout);
}
static void ti_leave(void *d, struct zwp_text_input_v3 *ti, struct wl_surface *s) {
    (void)d; (void)ti; (void)s;
    printf("TI_LEAVE\n"); fflush(stdout);
}
static void ti_preedit(void *d, struct zwp_text_input_v3 *ti, const char *text, int32_t cb, int32_t ce) {
    (void)d; (void)ti;
    printf("TI_PREEDIT text='%s' begin=%d end=%d\n", text ? text : "", cb, ce); fflush(stdout);
}
static void ti_commit_str(void *d, struct zwp_text_input_v3 *ti, const char *text) {
    (void)d; (void)ti;
    printf("TI_COMMIT_STRING text='%s'\n", text ? text : ""); fflush(stdout);
}
static void ti_delete(void *d, struct zwp_text_input_v3 *ti, uint32_t b, uint32_t a) {
    (void)d; (void)ti; (void)b; (void)a;
}
static void ti_done(void *d, struct zwp_text_input_v3 *ti, uint32_t serial) {
    (void)d; (void)ti;
    last_done_serial = serial;
    printf("TI_DONE serial=%u\n", serial); fflush(stdout);
}
static const struct zwp_text_input_v3_listener ti_l = {
    ti_enter, ti_leave, ti_preedit, ti_commit_str, ti_delete, ti_done,
};


/* hiragana */
static struct zwp_input_method_v2 *fake_im = NULL;
static uint32_t fake_done_count = 0;
static int fake_active = 0;
static int fake_keys = 0;
static struct wl_surface *fake_popup_surf = NULL;

static void fgrab_keymap(void *d, struct zwp_input_method_keyboard_grab_v2 *g, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)d; (void)g; (void)fmt; (void)size;
    if (fd >= 0) close(fd);
}
static void fgrab_key(void *d, struct zwp_input_method_keyboard_grab_v2 *g, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)g; (void)serial; (void)time;
    if (state != 1 || !fake_im || !fake_active) return;
    fake_keys++;
    if (key == 30) { /* hiragana */
        zwp_input_method_v2_set_preedit_string(fake_im, "\xE3\x81\x82", 0, 3); /* hiragana */
        zwp_input_method_v2_commit(fake_im, fake_done_count);
        printf("FAKE_IM_PREEDIT_SENT key=%u\n", key);
    } else if (key == 49 || fake_keys >= 2) { /* hiragana */
        zwp_input_method_v2_commit_string(fake_im, "NIHONGO");
        zwp_input_method_v2_set_preedit_string(fake_im, "", 0, 0);
        zwp_input_method_v2_commit(fake_im, fake_done_count);
        printf("FAKE_IM_COMMIT_SENT key=%u\n", key);
    }
    fflush(stdout);
}
static void fgrab_mods(void *d, struct zwp_input_method_keyboard_grab_v2 *g, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp) {
    (void)d; (void)g; (void)s; (void)dep; (void)lat; (void)lck; (void)grp;
}
static void fgrab_rep(void *d, struct zwp_input_method_keyboard_grab_v2 *g, int32_t r, int32_t dl) {
    (void)d; (void)g; (void)r; (void)dl;
}
static const struct zwp_input_method_keyboard_grab_v2_listener fgrab_l = {
    fgrab_keymap, fgrab_key, fgrab_mods, fgrab_rep,
};

static void fim_activate(void *d, struct zwp_input_method_v2 *im) {
    (void)d; (void)im;
    fake_active = 1;
    printf("FAKE_IM_ACTIVATE\n"); fflush(stdout);
}
static void fim_deactivate(void *d, struct zwp_input_method_v2 *im) {
    (void)d; (void)im;
    fake_active = 0;
    printf("FAKE_IM_DEACTIVATE\n"); fflush(stdout);
}
static void fim_surr(void *d, struct zwp_input_method_v2 *im, const char *t, uint32_t c, uint32_t a) {
    (void)d; (void)im; (void)t; (void)c; (void)a;
}
static void fim_cause(void *d, struct zwp_input_method_v2 *im, uint32_t c) { (void)d; (void)im; (void)c; }
static void fim_ctype(void *d, struct zwp_input_method_v2 *im, uint32_t h, uint32_t p) { (void)d; (void)im; (void)h; (void)p; }
static void fim_done(void *d, struct zwp_input_method_v2 *im) {
    (void)d; (void)im;
    fake_done_count++;
    if (!fake_popup_surf) {
        fake_popup_surf = wl_compositor_create_surface(comp);
        struct zwp_input_popup_surface_v2 *ps = zwp_input_method_v2_get_input_popup_surface(im, fake_popup_surf);
        (void)ps;
        struct wl_buffer *b = make_buf(220, 44, 0xffffcc33u);
        wl_surface_attach(fake_popup_surf, b, 0, 0);
        wl_surface_damage(fake_popup_surf, 0, 0, 220, 44);
        wl_surface_commit(fake_popup_surf);
        printf("FAKE_IM_POPUP_COMMITTED\n");
    }
    zwp_input_method_v2_commit(fake_im, fake_done_count);
    printf("FAKE_IM_DONE count=%u\n", fake_done_count); fflush(stdout);
}
static void fim_unavail(void *d, struct zwp_input_method_v2 *im) { (void)d; (void)im; printf("FAKE_IM_UNAVAILABLE\n"); fflush(stdout); }
static const struct zwp_input_method_v2_listener fim_l = {
    fim_activate, fim_deactivate, fim_surr, fim_cause, fim_ctype, fim_done, fim_unavail,
};

static int run_fake_im(int iters) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 1;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_l, NULL);
    wl_display_roundtrip(dpy);
    if (!immgr || !seat || !comp || !shm) { fprintf(stderr, "missing IM globals\n"); return 2; }
    fake_im = zwp_input_method_manager_v2_get_input_method(immgr, seat);
    zwp_input_method_v2_add_listener(fake_im, &fim_l, NULL);
    struct zwp_input_method_keyboard_grab_v2 *gr = zwp_input_method_v2_grab_keyboard(fake_im);
    zwp_input_method_keyboard_grab_v2_add_listener(gr, &fgrab_l, NULL);
    wl_display_flush(dpy);
    for (int i = 0; i < iters; i++) {
        usleep(30000);
        if (wl_display_dispatch_pending(dpy) < 0) break;
        if (wl_display_prepare_read(dpy) == 0) {
            struct pollfd pfd = { wl_display_get_fd(dpy), POLLIN, 0 };
            if (poll(&pfd, 1, 100) > 0) wl_display_read_events(dpy);
            else wl_display_cancel_read(dpy);
        }
        wl_display_flush(dpy);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    int is_sub = strcmp(argv[1], "subsurface") == 0;
    int is_ime = strcmp(argv[1], "ime-client") == 0 || strcmp(argv[1], "ime-client-de") == 0;
    if (strcmp(argv[1], "fake-im") == 0) return run_fake_im(argc > 2 ? atoi(argv[2]) : 300);
    if (!is_sub && !is_ime) return 1;

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 2;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, is_sub ? &reg_sub_l : &reg_l, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !wm_base) return 3;
    xdg_wm_base_add_listener(wm_base, &wm_l, NULL);

    struct wl_surface *root = wl_compositor_create_surface(comp);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm_base, root);
    xdg_surface_add_listener(xs, &xs_l, NULL);
    struct xdg_toplevel *tl = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(tl, &tl_l, NULL);
    xdg_toplevel_set_title(tl, is_ime ? "M3B-IME-TARGET" : "M3B-SUB-ROOT");
    xdg_toplevel_set_app_id(tl, is_ime ? "m3b-ime" : "m3b-sub");
    wl_surface_commit(root);
    for (int i = 0; i < 50 && !configured; i++) wl_display_roundtrip(dpy);

    if (is_ime) {
        if (!timgr || !seat) { fprintf(stderr, "missing text-input manager or seat\n"); return 4; }
        struct wl_buffer *b = make_buf(500, 260, 0xff243044u);
        wl_surface_attach(root, b, 0, 0);
        wl_surface_damage(root, 0, 0, 500, 260);
        wl_surface_commit(root);
        wl_display_roundtrip(dpy);

        struct zwp_text_input_v3 *ti = zwp_text_input_manager_v3_get_text_input(timgr, seat);
        zwp_text_input_v3_add_listener(ti, &ti_l, NULL);
        zwp_text_input_v3_enable(ti);
        zwp_text_input_v3_set_cursor_rectangle(ti, 20, 36, 4, 20);
        zwp_text_input_v3_set_content_type(ti, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE, ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
        zwp_text_input_v3_commit(ti);
        wl_display_flush(dpy);
        printf("TI_ENABLED title_arg=%s\n", argc > 2 ? argv[2] : "none"); fflush(stdout);
    } else {

        struct wl_surface *sub = wl_compositor_create_surface(comp);
        struct wl_subsurface *sub_obj = wl_subcompositor_get_subsurface(subcomp_global, sub, root);
        wl_subsurface_set_desync(sub_obj);
        wl_subsurface_set_position(sub_obj, 50, 40);
        struct wl_buffer *b_sub = make_buf(120, 80, 0xff22cc44u);
        struct wl_buffer *b_root = make_buf(400, 300, 0xff1c2a4au);
        wl_surface_attach(sub, b_sub, 0, 0);
        wl_surface_damage(sub, 0, 0, 120, 80);
        wl_surface_commit(sub);
        wl_surface_attach(root, b_root, 0, 0);
        wl_surface_damage(root, 0, 0, 400, 300);
        wl_surface_commit(root);
        wl_display_roundtrip(dpy);
        printf("SUBSURFACE_COMMITTED\n"); fflush(stdout);
    }

    int max_iter = (argc > 2) ? atoi(argv[2]) * 10 : 4000;
    if (max_iter <= 0) max_iter = 4000;
    for (int i = 0; i < max_iter; i++) {
        usleep(30000);
        if (wl_display_dispatch_pending(dpy) < 0) break;
        if (wl_display_prepare_read(dpy) == 0) {
            struct pollfd pfd = { wl_display_get_fd(dpy), POLLIN, 0 };
            if (poll(&pfd, 1, 100) > 0) wl_display_read_events(dpy);
            else wl_display_cancel_read(dpy);
        }
        wl_display_flush(dpy);
    }
    return 0;
}
