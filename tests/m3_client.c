#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <wayland-client.h>
#include "wlr-layer-shell-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "primary-selection-client-protocol.h"

static struct wl_compositor *comp = NULL;
static struct wl_shm *shm = NULL;
static struct wl_output *output = NULL;
static struct zwlr_layer_shell_v1 *layer_shell = NULL;
static struct wl_data_device_manager *ddm = NULL;
static struct wl_seat *seat = NULL;
static struct zwp_primary_selection_device_manager_v1 *psm = NULL;

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data; (void)ver;
    if (!strcmp(iface, wl_compositor_interface.name)) {
        comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, wl_shm_interface.name)) {
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (!strcmp(iface, wl_output_interface.name)) {
        output = wl_registry_bind(r, name, &wl_output_interface, 2);
    } else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) {
        layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
    } else if (!strcmp(iface, wl_data_device_manager_interface.name)) {
        ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
    } else if (!strcmp(iface, wl_seat_interface.name)) {
        seat = wl_registry_bind(r, name, &wl_seat_interface, 3);
    } else if (!strcmp(iface, zwp_primary_selection_device_manager_v1_interface.name)) {
        psm = wl_registry_bind(r, name, &zwp_primary_selection_device_manager_v1_interface, 1);
    }
}
static void reg_global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_global_remove };

static struct wl_buffer *make_color_buffer(uint32_t w, uint32_t h, uint32_t argb) {
    size_t stride = w * 4, size = stride * h;
    int fd = memfd_create("m3buf", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) { if (fd >= 0) close(fd); return NULL; }
    uint32_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return NULL; }
    for (size_t i = 0; i < w * h; i++) p[i] = argb;
    munmap(p, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    close(fd);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, (int32_t)w, (int32_t)h, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    return b;
}

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    int *seen = data;
    *seen = 1;
    (void)w; (void)h;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) { (void)data; (void)ls; }
static const struct zwlr_layer_surface_v1_listener layer_listener = { layer_configure, layer_closed };

static int run_layer(int argc, char **argv, int is_bg) {
    (void)argc;
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) { fprintf(stderr, "cannot connect to wayland\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !layer_shell) {
        fprintf(stderr, "missing globals comp=%p shm=%p ls=%p\n", (void*)comp, (void*)shm, (void*)layer_shell);
        return 2;
    }
    struct wl_surface *surf = wl_compositor_create_surface(comp);
    struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(layer_shell, surf, NULL,
        is_bg ? ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND : ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        is_bg ? "m3-background" : "m3-panel");

    uint32_t h = is_bg ? 0 : 36;
    uint32_t w = 0;
    if (is_bg) {
        zwlr_layer_surface_v1_set_anchor(ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                              ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(ls, 0, 0);
        zwlr_layer_surface_v1_set_exclusive_zone(ls, 0);
    } else {
        zwlr_layer_surface_v1_set_anchor(ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                              ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(ls, 0, h);
        zwlr_layer_surface_v1_set_exclusive_zone(ls, 40);
    }
    int configured = 0;
    zwlr_layer_surface_v1_add_listener(ls, &layer_listener, &configured);
    wl_surface_commit(surf);

    for (int i = 0; i < 50 && !configured; i++) {
        if (wl_display_dispatch(dpy) < 0) return 3;
    }
    uint32_t bw = w ? w : 1280, bh = h ? h : 720;
    struct wl_buffer *b = make_color_buffer(bw, bh, is_bg ? 0xFF12243A : 0xFFD0741E);
    if (!b) { fprintf(stderr, "failed to create shm buffer\n"); return 4; }
    wl_surface_attach(surf, b, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, (int32_t)bw, (int32_t)bh);
    wl_surface_commit(surf);
    wl_display_flush(dpy);
    printf("LAYER_%s_COMMITTED %ux%u\n", is_bg ? "BG" : "PANEL", bw, bh);
    fflush(stdout);

    /* Stay alive so the compositor displays us; exit cleanly on timeout or signal. */
    for (int i = 0; i < 80; i++) {
        struct pollfd pfd = { wl_display_get_fd(dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) break;
        if (pr > 0) {
            if (wl_display_dispatch(dpy) < 0) break;
        }
    }
    fprintf(stderr, "LAYER_%s_EXIT clean\n", is_bg ? "BG" : "PANEL");
    return 0;
}

/* ---------------- Clipboard owner & paste modes ---------------- */

static const char *CLIP_TEXT = "TESSERA_CLIP_OK_42";
static int got_clip_mime = 0;
static int clip_selected = 0;
static struct wl_data_offer *current_offer = NULL;

static void clip_send(void *data, struct wl_data_source *src, const char *mime, int32_t fd) {
    (void)data; (void)src;
    printf("CLIP_SOURCE_SEND mime=%s\n", mime); fflush(stdout);
    if (fd >= 0) {
        ssize_t n = write(fd, CLIP_TEXT, strlen(CLIP_TEXT));
        fprintf(stderr, "[m3_client] clip wrote %zd bytes to fd %d\n", n, fd); fflush(stderr);
        close(fd);
    }
}
static void clip_cancelled(void *data, struct wl_data_source *src) { (void)data; (void)src; printf("CLIP_SOURCE_CANCELLED\n"); fflush(stdout); }
static void clip_target(void *data, struct wl_data_source *src, const char *mime) { (void)data; (void)src; (void)mime; }
static void clip_action(void *data, struct wl_data_source *src, uint32_t a) { (void)data; (void)src; (void)a; }
static const struct wl_data_source_listener source_listener = {
    .target = clip_target, .send = clip_send, .cancelled = clip_cancelled, .action = clip_action,
};

static void pclip_send(void *data, struct zwp_primary_selection_source_v1 *src, const char *mime, int32_t fd) {
    (void)data; (void)src; (void)mime;
    printf("PRIMARY_SOURCE_SEND\n"); fflush(stdout);
    if (fd >= 0) {
        ssize_t n = write(fd, CLIP_TEXT, strlen(CLIP_TEXT));
        fprintf(stderr, "[m3_client] primary wrote %zd bytes to fd %d\n", n, fd); fflush(stderr);
        close(fd);
    }
}
static void pclip_cancelled(void *data, struct zwp_primary_selection_source_v1 *src) { (void)data; (void)src; }
static const struct zwp_primary_selection_source_v1_listener ps_source_listener = {
    .send = pclip_send,
    .cancelled = pclip_cancelled,
};
/* Header has offer/cancelled/send order; assign via field names above is safe. */

static int run_clip_owner(void) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 1;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!ddm || !seat || !psm) { fprintf(stderr, "missing globals for clip owner\n"); return 1; }
    struct wl_data_device *dd = wl_data_device_manager_get_data_device(ddm, seat);

    /* Attach source listener via a registered listener on each source */
    struct wl_data_source *src = wl_data_device_manager_create_data_source(ddm);
    wl_data_source_add_listener(src, &source_listener, NULL);
    wl_data_source_offer(src, "text/plain;charset=utf-8");
    wl_data_source_offer(src, "text/plain");
    wl_data_device_set_selection(dd, src, 100);

    struct zwp_primary_selection_source_v1 *psrc = zwp_primary_selection_device_manager_v1_create_source(psm);
    zwp_primary_selection_source_v1_add_listener(psrc, &ps_source_listener, NULL);
    zwp_primary_selection_source_v1_offer(psrc, "UTF8_STRING");
    zwp_primary_selection_source_v1_offer(psrc, "text/plain;charset=utf-8");
    struct zwp_primary_selection_device_v1 *pdd = zwp_primary_selection_device_manager_v1_get_device(psm, seat);
    zwp_primary_selection_device_v1_set_selection(pdd, psrc, 101);

    wl_display_flush(dpy);
    printf("CLIP_OWNER_READY\n"); fflush(stdout);

    for (int i = 0; i < 60; i++) {
        struct pollfd pfd = { wl_display_get_fd(dpy), POLLIN, 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) break;
        if (pr > 0) {
            if (wl_display_dispatch(dpy) < 0) break;
        }
    }
    return 0;
}

static void offer_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    (void)data; (void)offer;
    if (mime && strstr(mime, "text/plain")) got_clip_mime = 1;
    printf("OFFER_MIME %s\n", mime); fflush(stdout);
}
static void offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_offer, .source_actions = offer_source_actions, .action = offer_action,
};

static void dd_data_offer(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)data; (void)dd;
    current_offer = offer;
    wl_data_offer_add_listener(offer, &offer_listener, NULL);
}
static void dd_enter(void *d, struct wl_data_device *dd, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) { (void)d;(void)dd;(void)s;(void)sf;(void)x;(void)y;(void)o; }
static void dd_leave(void *d, struct wl_data_device *dd) { (void)d;(void)dd; }
static void dd_motion(void *d, struct wl_data_device *dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d;(void)dd;(void)t;(void)x;(void)y; }
static void dd_drop(void *d, struct wl_data_device *dd) { (void)d;(void)dd; }
static void dd_selection(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    (void)data; (void)dd; (void)offer;
    clip_selected = 1;
}
static const struct wl_data_device_listener dd_listener = {
    .data_offer = dd_data_offer, .enter = dd_enter, .leave = dd_leave,
    .motion = dd_motion, .drop = dd_drop, .selection = dd_selection,
};

static int ps_offer_mime = 0;
static int ps_selected = 0;
static struct zwp_primary_selection_offer_v1 *ps_offer = NULL;
static void psoffer_offer(void *d, struct zwp_primary_selection_offer_v1 *o, const char *mime) {
    (void)d; (void)o;
    if (mime && strstr(mime, "text/plain")) ps_offer_mime = 1;
}
static const struct zwp_primary_selection_offer_v1_listener psoffer_listener = { .offer = psoffer_offer };
static void pdd_offer(void *d, struct zwp_primary_selection_device_v1 *dd, struct zwp_primary_selection_offer_v1 *o) {
    (void)d; (void)dd; ps_offer = o; zwp_primary_selection_offer_v1_add_listener(o, &psoffer_listener, NULL);
}
static void pdd_selection(void *d, struct zwp_primary_selection_device_v1 *dd, struct zwp_primary_selection_offer_v1 *o) {
    (void)d; (void)dd; (void)o; ps_selected = 1;
}
static const struct zwp_primary_selection_device_v1_listener pdd_listener = { .data_offer = pdd_offer, .selection = pdd_selection };

static int read_from_fd(int fd, char *buf, size_t cap) {
    size_t total = 0;
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        int r = poll(&p, 1, 4000);
        fprintf(stderr, "[m3_client] pipe poll ret=%d revents=%x\n", r, p.revents); fflush(stderr);
        if (r <= 0) return -1;
        ssize_t n = read(fd, buf + total, cap - 1 - total);
        if (n < 0) { fprintf(stderr, "[m3_client] pipe read errno=%d\n", errno); return -2; }
        if (n == 0) break;
        total += (size_t)n;
        if (total >= cap - 1) break;
    }
    buf[total] = 0;
    return (int)total;
}

static int run_clip_paste(void) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 1;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!ddm || !seat) { fprintf(stderr, "missing globals for clip paste\n"); return 1; }
    struct wl_data_device *dd = wl_data_device_manager_get_data_device(ddm, seat);
    wl_data_device_add_listener(dd, &dd_listener, NULL);

    struct zwp_primary_selection_device_v1 *pdd = NULL;
    if (psm) {
        pdd = zwp_primary_selection_device_manager_v1_get_device(psm, seat);
        zwp_primary_selection_device_v1_add_listener(pdd, &pdd_listener, NULL);
    }

    wl_display_flush(dpy);
    for (int i = 0; i < 10 && (!clip_selected || !got_clip_mime || !ps_offer); i++) {
        wl_display_flush(dpy);
        struct pollfd p = { wl_display_get_fd(dpy), POLLIN, 0 };
        if (poll(&p, 1, 100) <= 0) continue;
        if (wl_display_dispatch(dpy) < 0) break;
    }
    if (!clip_selected || !current_offer || !got_clip_mime) {
        fprintf(stderr, "CLIP_PASTE_FAIL no selection offer (sel=%d offer=%p mime=%d)\n", clip_selected, (void*)current_offer, got_clip_mime);
        return 2;
    }

    int fds[2];
    if (pipe(fds) != 0) return 3;
    wl_data_offer_receive(current_offer, "text/plain;charset=utf-8", fds[1]);
    close(fds[1]);
    wl_display_flush(dpy);

    char buf[256];
    int n = read_from_fd(fds[0], buf, sizeof(buf));
    close(fds[0]);
    if (n < 0 || strcmp(buf, CLIP_TEXT) != 0) {
        fprintf(stderr, "CLIP_PASTE_FAIL read n=%d text='%s'\n", n, n >= 0 ? buf : "");
        return 4;
    }
    printf("CLIP_PASTE_OK text=%s\n", buf); fflush(stdout);

    if (pdd && ps_offer) {
        int pf[2];
        pipe(pf);
        zwp_primary_selection_offer_v1_receive(ps_offer, "text/plain;charset=utf-8", pf[1]);
        close(pf[1]);
        wl_display_flush(dpy);
        int pn = read_from_fd(pf[0], buf, sizeof(buf));
        close(pf[0]);
        if (pn > 0 && strcmp(buf, CLIP_TEXT) == 0) {
            printf("PRIMARY_PASTE_OK text=%s\n", buf);
        } else {
            fprintf(stderr, "PRIMARY_PASTE_FAIL n=%d text='%s'\n", pn, pn >= 0 ? buf : "");
            return 5;
        }
    }
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: m3_client <panel|background|clip-owner|clip-paste>\n"); return 1; }
    /* Connect first via mode-specific helpers (registry globals bound per mode). */
    if (strcmp(argv[1], "panel") == 0 || strcmp(argv[1], "background") == 0) {
        return run_layer(argc, argv, strcmp(argv[1], "background") == 0);
    }
    if (strcmp(argv[1], "clip-owner") == 0) return run_clip_owner();
    return run_clip_paste();
}
